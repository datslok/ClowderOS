#include "init/memory.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/paging.h"
#include "arch/pcid.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/safe_return.h"
#include "arch/sections.h"
#include "arch/spinlock.h"
#include "arch/user_access.h"
#include "lib/bitmap.h"
#include "lib/errno.h"
#include "lib/memory.h"
#define LOG_PREFIX "boot: "
#include "log/log.h"
#include "log/panic.h"
#include "mm/direct_map.h"
#include "mm/early.h"
#include "mm/io_map.h"
#include "mm/kernel_image.h"
#include "mm/kernel_mtrr.h"
#include "mm/layout.h"
#include "mm/memory_stats.h"
#include "mm/page_array.h"
#include "mm/tlb.h"
#include "proc/process.h"
#include "random/kernel_random.h"
#include "sched/kernel_sched.h"
#include "smp/cores.h"
#include "smp/kernel_call.h"
#include "smp/kernel_stop.h"

static constexpr uint64_t BYTES_PER_KIB = 1024;
static constexpr uint64_t BYTES_PER_MIB = 1024 * 1024;
// Written into a page from the buddy at boot and read back: no address looks like it.
static constexpr uint64_t BUDDY_CHECK_PATTERN = 0x5a5a5a5a5a5a5a5a;

// The kernel's boot stack: a kernel stack's size (mm/layout.h), above a guard page the tables leave unmapped, so an
// overflow faults instead of writing over the data below. Static: Limine's stack lies in its reclaimable memory.
static constexpr size_t BOOT_STACK_SIZE = KERNEL_STACK_SIZE;
static alignas(PAGE_SIZE) unsigned char bootStack[PAGE_SIZE + BOOT_STACK_SIZE];

// The early allocator's lists, static: about 10 KB.
static struct EarlyMemory earlyMemory;
static struct EarlyTables earlyTables = {.early = &earlyMemory};
// The early tables for the boot's device mappings, until the buddy's take over.
static struct PageTableMemory earlyTableMemory;
static struct IoMap ioMapArea;

static void writeCr3(void *, uint64_t value) {
    cpuWriteCr3(value);
}

static void invalidatePage(void *, uint64_t virtual) {
    cpuInvalidatePage(virtual);
}

static void invalidatePageOf(void *, uint64_t number, uint64_t virtual) {
    cpuInvpcid(INVPCID_ADDRESS, number, virtual);
}

static void flushPage(void *, uint64_t virtual) {
    pcidFlushKernelPage(&pcidCpu, THIS_CORE_POINTER(pcidCore), virtual);
}

// Linux's native_flush_tlb_global, whose INVPCID is "considerably faster than a pair of writes to CR4".
static void flushAll(void *) {
    if (pcidCpu.invpcid) {
        cpuInvpcid(INVPCID_ALL, 0, 0);
    } else {
        cpuFlushAllTlb(cpuReadCr4());
    }
}

// Preemption off, so the flush and the note of it are the same core's. A thread moved before the others are called
// loads the new generation on its new core; its old one is called with them.
static void flushSpace(void *, struct AddressSpace *space, uint64_t generation, uint64_t start, uint64_t pages,
                       bool freedTables) {
    const struct PcidChange change = {.spaceId = space->id, .generation = generation, .start = start, .pages = pages};
    preemptDisable();
    pcidFlush(&pcidCpu, THIS_CORE_POINTER(pcidCore), &change);
    preemptEnable();
    if (freedTables) {
        schedTablesFreed(space, generation);
    }
}

// INVLPGB for the host (ASID 0), every PCID, global entries too; the address compared, so only the range goes, as
// FreeBSD's (Linux's leaves the address out, which flushes every address: docs/research/TLB.md).
static void broadcastPages(void *context, uint64_t virtual, uint64_t pages) {
    (void)context;
    cpuInvlpgb(virtual | INVLPGB_VA | INVLPGB_INCLUDE_GLOBAL | INVLPGB_ASID, (uint32_t)(pages - 1), 0);
}

static void broadcastAll(void *context) {
    (void)context;
    cpuInvlpgb(INVLPGB_INCLUDE_GLOBAL | INVLPGB_ASID, 0, 0);
}

static bool syncTwice;

static void broadcastWait(void *context) {
    (void)context;
    cpuTlbsync();
    if (syncTwice) {
        cpuTlbsync();
    }
}

// The fence orders the tables' change before the read of the online cores; a core coming online flushes after
// setting its bit (smp/wake.c), so one of the two sees the other. Alone, nothing to ask, interrupts on or off.
static bool runOnOthers(void *context, void (*run)(void *argument), void *argument) {
    (void)context;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return smpOnlineCount() <= 1 || smpCallOthers(run, argument);
}

static void panicOnUnreached(void *context, uint64_t start, uint64_t size) {
    (void)context;
    panic("a TLB flush of %llx, %llu bytes, could not reach the other cores: interrupts are off",
          (unsigned long long)start, (unsigned long long)size);
}

// Filled once by startTlb, before the first flush: INVLPGB is known only from CPUID.
static struct TlbOps kernelTlb = {
    .flushPage = flushPage,
    .flushAll = flushAll,
    .broadcastPages = broadcastPages,
    .broadcastAll = broadcastAll,
    .broadcastWait = broadcastWait,
    .runOnOthers = runOnOthers,
    .unreached = panicOnUnreached,
};

static void startTlb(struct KernelMemory *memory) {
    struct TlbCpu cpu = {
        .amd = cpuIsAmd(),
        .intel = cpuIsIntel(),
        .family = cpuFamily(),
        .model = cpuModel(),
        .invlpgb = cpuHas(CPU_INVLPGB),
        .invlpgbCount = cpuHas(CPU_INVLPGB) ? (uint16_t)cpuid(0x80000008, 0).edx : 0,
        .tlbsyncFixed = cpuHas(CPU_TLBSYNC_FIXED),
        .globalPages = cpuHas(CPU_GLOBAL_PAGES),
        .pcid = cpuHas(CPU_PCID),
        .invpcid = cpuHas(CPU_INVPCID),
        .microcode = cpuIsIntel() ? cpuIntelMicrocode() : 0,
    };
    struct TlbBroadcast broadcast = tlbBroadcastFor(cpu);
    kernelTlb.broadcastMost = broadcast.mostPages;
    syncTwice = broadcast.syncTwice;
    struct TlbPcid pcid = tlbPcidFor(&kernelLog, cpu);
    memory->pcid = pcid.pcid;
    pcidCpu = (struct PcidCpu){
        .pcid = pcid.pcid,
        .invpcid = pcid.invpcid,
        .isolated = memory->isolated,
        .writeCr3 = writeCr3,
        .invalidatePage = invalidatePage,
        .invalidatePageOf = invalidatePageOf,
    };
}

static void panicOnBadIoUnmap(void *context, const void *address) {
    (void)context;
    panic("bad ioUnmap of %p: not a mapping ioMap handed out", address);
}

// The image's physical address for one of its virtual ones: the loader placed it in one piece.
static uint64_t imagePhysical(const struct BootInfo *info, uintptr_t virtual) {
    return info->kernelPhysicalBase + (virtual - info->kernelVirtualBase);
}

// Reads virtual back from the tables: it must reach physical with bits & mask == wanted, or the kernel panics, saying
// what was checked.
static void expectMapped(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t physical,
                         uint64_t mask, uint64_t wanted, const char *what) {
    struct PageTranslation translation = {};
    int error = pageTableTranslate(memory, root, virtual, &translation);
    if (error != 0 || translation.physical != physical || (translation.flags & mask) != wanted) {
        panic("page tables wrong for %s at %llx (error %d, flags %llx)", what, (unsigned long long)virtual, error,
              (unsigned long long)translation.flags);
    }
}

// The kernel's code, read-only data and data read-only after init, in physical memory: one stretch.
static struct DirectMapApart imageReadOnly(const struct BootInfo *info) {
    return (struct DirectMapApart){
        .base = imagePhysical(info, (uintptr_t)kernelCodeStart),
        .end = imagePhysical(info, (uintptr_t)kernelRoAfterInitEnd),
    };
}

static void buildDirectMap(const struct BootInfo *info, const struct PageTableMemory *memory, uint64_t root) {
    uint64_t largestPage = cpuHas(CPU_1G_PAGES) ? PAGE_SIZE_1G : PAGE_SIZE_2M;
    uint64_t mappedBytes = 0;
    int error = directMapBuild(memory, root, kernelLayout.directMapStart, info->memoryRegions, info->memoryRegionCount,
                               largestPage, imageReadOnly(info), &mappedBytes);
    if (error != 0) {
        panic("direct map not built (error %d)", error);
    }
    // The hand-over's copy lies in the kernel's own RAM, so it is in the direct map.
    uint64_t physical = imagePhysical(info, (uintptr_t)info);
    expectMapped(memory, root, kernelLayout.directMapStart + physical, physical, PAGE_WRITE | PAGE_NO_EXECUTE,
                 PAGE_WRITE | PAGE_NO_EXECUTE, "the direct map");
    // One line with KASLR's, so a big font's screen still shows the boot's first lines (boot-screen-large-test).
    const char *pages = largestPage == PAGE_SIZE_1G ? "1 GiB" : "2 MiB";
    if (layoutKaslrOff()) {
        logInfo("direct map: %llu MiB, pages up to %s; KASLR: off (nokaslr), the regions at their fixed places",
                (unsigned long long)(mappedBytes / BYTES_PER_MIB), pages);
        return;
    }
    // clang-format off
    logInfo("direct map: %llu MiB, pages up to %s; KASLR: it (%llu TiB), vmalloc and the page array moved in 1 GiB "
            "steps through %llu TiB",
            (unsigned long long)(mappedBytes / BYTES_PER_MIB), pages,
            (unsigned long long)(kernelLayout.directMapSize >> 40), (unsigned long long)(kernelLayout.room >> 40));
    // clang-format on
}

static void mapKernelImage(const struct BootInfo *info, const struct PageTableMemory *memory, uint64_t root) {
    const struct KernelImage image = {
        .virtualBase = info->kernelVirtualBase,
        .physicalBase = info->kernelPhysicalBase,
        .textStart = (uintptr_t)kernelCodeStart,
        .textEnd = pageUp((uintptr_t)kernelCodeEnd),
        .rodataStart = (uintptr_t)kernelRodataStart,
        .rodataEnd = (uintptr_t)kernelRodataEnd,
        .dataStart = (uintptr_t)kernelDataStart,
        .roAfterInitEnd = (uintptr_t)kernelRoAfterInitEnd,
        .dataEnd = (uintptr_t)kernelDataEnd,
        .guardPage = (uintptr_t)bootStack,
    };
    int error = kernelImageMap(memory, root, &image);
    if (error != 0) {
        panic("kernel image not mapped (error %d)", error);
    }
    const uint64_t rights = PAGE_WRITE | PAGE_NO_EXECUTE;
    uintptr_t code = (uintptr_t)memoryStart;
    expectMapped(memory, root, code, imagePhysical(info, code), rights, 0, "the kernel's code");
    expectMapped(memory, root, image.rodataStart, imagePhysical(info, image.rodataStart), rights, PAGE_NO_EXECUTE,
                 "the kernel's read-only data");
    uintptr_t stack = image.guardPage + PAGE_SIZE;
    expectMapped(memory, root, stack, imagePhysical(info, stack), rights, rights, "the boot stack");
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory, root, image.guardPage, &translation) != -EFAULT) {
        panic("the boot stack's guard page is mapped");
    }
    logInfo("kernel image: %llu KiB code, %llu KiB read-only, %llu KiB data; never writable and executable",
            (unsigned long long)((image.textEnd - image.textStart) / BYTES_PER_KIB),
            (unsigned long long)((image.rodataEnd - image.rodataStart) / BYTES_PER_KIB),
            (unsigned long long)((image.dataEnd - image.dataStart) / BYTES_PER_KIB));
}

// Limine's framebuffer address lies in its direct map; ours holds only RAM, so the screen gets its own mapping.
static void *mapScreen(const struct BootInfo *info, const struct PageTableMemory *memory, uint64_t root) {
    if (!info->hasFramebuffer) {
        return nullptr;
    }
    const struct BootFramebuffer *framebuffer = &info->framebuffer;
    uint64_t physical = (uintptr_t)framebuffer->address - info->directMapOffset;
    uint64_t size = framebuffer->pitch * framebuffer->height;
    void *address = nullptr;
    int error = ioMap(&ioMapArea, physical, size, PAGE_TYPE_WRITE_COMBINING | PAGE_WRITE, &address);
    if (error != 0) {
        panic("screen not mapped (error %d)", error);
    }
    const uint64_t type = PAGE_WRITE_THROUGH | PAGE_CACHE_DISABLE;
    expectMapped(memory, root, (uintptr_t)address, physical, type, PAGE_TYPE_WRITE_COMBINING, "the screen");
    logInfo("screen mapped: %llu KiB write-combining at %p", (unsigned long long)(pageUp(size) / BYTES_PER_KIB),
            address);
    return address;
}

// Whole pages, as the early allocator hands out: ACPI asks for a few blocks (its list, the MADT's one block), so the
// rounding costs a few KiB once.
void *memoryEarlyAllocate(size_t size) {
    uint64_t physical = 0;
    uint64_t pages = (size + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    if (earlyMemoryAllocate(&earlyMemory, pages, PAGE_SIZE, &physical) != 0) {
        return nullptr;
    }
    return directMapAddress(physical);
}

int memoryMapFirmware(uint64_t physical, uint64_t size, const void **address) {
    void *mapped = nullptr;
    int error = ioMap(&ioMapArea, physical, size, PAGE_TYPE_WRITE_BACK, &mapped);
    *address = mapped;
    return error;
}

void memoryUnmap(const void *address) {
    ioUnmap(&ioMapArea, address);
}

int memoryMapRegisters(uint64_t physical, uint64_t size, void **address) {
    return ioMap(&ioMapArea, physical, size, PAGE_TYPE_UNCACHED | PAGE_WRITE, address);
}

static uint32_t pickRandom(void *context, uint32_t bound) {
    return randomBelow(context, bound);
}

static uint32_t pickFirst(void *, uint32_t) {
    return 0;
}

// The safe return's one page, twice, the only code outside the image.
static void mapSafeReturn(const struct BootInfo *info, const struct PageTableMemory *tables,
                          struct KernelMemory *memory) {
    if (!memory->wantsSafeReturn) {
        return;
    }
    memory->safeReturn = layoutSafeReturn(info->kernelVirtualBase, (uintptr_t)kernelDataEnd,
                                          layoutKaslrOff() ? pickFirst : pickRandom, kernelRandom());
    uint64_t physical = imagePhysical(info, (uintptr_t)safeReturnPage);
    const uint64_t pages[] = {memory->safeReturn, memory->safeReturn + SAFE_RETURN_SECOND_PAGE};
    for (size_t index = 0; index < sizeof(pages) / sizeof(pages[0]); index++) {
        int error = pageTableMap(tables, memory->pageTable, pages[index], physical, PAGE_SIZE, PAGE_GLOBAL, PAGE_SIZE);
        if (error != 0) {
            panic("the safe return not mapped (error %d)", error);
        }
        expectMapped(tables, memory->pageTable, pages[index], physical, PAGE_WRITE | PAGE_NO_EXECUTE, 0,
                     "the safe return");
    }
}

// KASLR's regions, before any table maps them (docs/research/KASLR.md): Linux's walk on the kernel's generator, or the
// fixed places with nokaslr, as Linux's. Where they went is not logged, as Linux keeps it out of its log; the direct
// map's line says how.
static void chooseLayout(const struct BootInfo *info) {
    if (layoutKaslrOff()) {
        if (info->kernelSlide != 0) {
            logWarning("nokaslr: the loader slid the kernel anyway; set kaslr: no in limine.conf too");
        }
        return;
    }
    uint64_t ramTop = directMapRamTop(info->memoryRegions, info->memoryRegionCount);
    layoutRandomize(&kernelLayout, ramTop, pickRandom, kernelRandom());
}

void memoryStart(const struct BootInfo *info, struct KernelMemory *memory) {
    chooseLayout(info);
    startTlb(memory);
    earlyMemoryInit(&earlyMemory, info->memoryRegions, info->memoryRegionCount);
    logInfo("early allocator: %llu MiB above 1 MiB",
            (unsigned long long)(earlyMemoryFreeBytes(&earlyMemory) / BYTES_PER_MIB));
    // Built through the loader's direct map, which is live until the switch.
    earlyTables.directMapOffset = info->directMapOffset;
    earlyTableMemory = earlyPageTableMemory(&earlyTables);
    earlyTableMemory.dropped = memory->isolated ? PAGE_GLOBAL : 0;
    const struct PageTableMemory *tables = &earlyTableMemory;
    uint64_t freeBefore = earlyMemoryFreeBytes(&earlyMemory);
    // At a multiple of 8 KiB, as Linux's init_top_pgt: to the isolated entries CR3's bit 12 means a program's table.
    if (earlyMemoryAllocate(&earlyMemory, PAGE_SIZE, 2 * PAGE_SIZE, &memory->pageTable) != 0) {
        panic("no page for the kernel's top-level table");
    }
    memset(tables->reach(tables->context, memory->pageTable), 0, PAGE_SIZE);
    const struct IoMapSetup ioMapSetup = {
        .start = kernelLayout.vmallocStart,
        .size = VMALLOC_SIZE,
        .tables = tables,
        .root = memory->pageTable,
        .tlb = &kernelTlb,
        .badUnmap = panicOnBadIoUnmap,
    };
    ioMapInit(&ioMapArea, &ioMapSetup);
    // Linux's preallocate_vmalloc_pages: vmalloc's top-level entries made now, as the only kernel region that grows
    // after boot, so the kernel half's top entries never change and every address space's copy of them holds.
    if (pageTablePrepareTop(tables, memory->pageTable, kernelLayout.vmallocStart, VMALLOC_SIZE) != 0) {
        panic("no pages for the vmalloc area's top-level tables");
    }
    buildDirectMap(info, tables, memory->pageTable);
    mapKernelImage(info, tables, memory->pageTable);
    mapSafeReturn(info, tables, memory);
    memory->framebuffer = mapScreen(info, tables, memory->pageTable);
    memory->bootStackBottom = (uintptr_t)bootStack + PAGE_SIZE;
    memory->bootStackTop = (uintptr_t)bootStack + sizeof(bootStack);
    logInfo("page tables: %llu KiB, not yet switched to",
            (unsigned long long)((freeBefore - earlyMemoryFreeBytes(&earlyMemory)) / BYTES_PER_KIB));
}

// Each CR4 bit set only when the CPU has its feature, and recorded for the log and the other cores.
static uint64_t protectionsFor(struct KernelMemory *memory) {
    memory->globalPages = cpuHas(CPU_GLOBAL_PAGES);
    memory->smep = cpuHas(CPU_SMEP);
    memory->smap = cpuHas(CPU_SMAP);
    memory->umip = cpuHas(CPU_UMIP);
    return memoryProtections(memory);
}

uint64_t memoryProtections(const struct KernelMemory *memory) {
    return (memory->globalPages ? CR4_GLOBAL_PAGES : 0) | (memory->smep ? CR4_SMEP : 0) |
           (memory->smap ? CR4_SMAP : 0) | (memory->umip ? CR4_UMIP : 0) | (memory->pcid ? CR4_PCID : 0);
}

void memorySwitch(struct BootInfo *info, struct KernelMemory *memory) {
    if (!cpuHas(CPU_NO_EXECUTE) || !cpuHas(CPU_PAT)) {
        panic("the CPU lacks no-execute or PAT, which the kernel's page tables need");
    }
    cpuWriteMsr(MSR_EFER, cpuReadMsr(MSR_EFER) | EFER_NO_EXECUTE);
    // Linux's cache_bp_init: the MTRRs read, then the PAT loaded.
    mtrrKernelStart();
    cpuLoadPat(PAT_LAYOUT);
    cpuWriteCr3(memory->pageTable);
    cpuWriteCr0(cpuReadCr0() | CR0_WRITE_PROTECT);
    // Setting the global-pages bit also empties the TLB of the loader's entries.
    cpuWriteCr4(cpuReadCr4() | protectionsFor(memory));
    userAccessSmap = memory->smap;
    earlyTables.directMapOffset = kernelLayout.directMapStart;
    info->directMapOffset = kernelLayout.directMapStart;
    if (info->hasFramebuffer) {
        info->framebuffer.address = memory->framebuffer;
    }
}

// The array's pages from the early allocator, aligned to their size so a 2 MiB one can be a huge page.
static int allocateArrayPage(void *context, uint64_t size, uint64_t *physical) {
    return earlyMemoryAllocate(context, size, size, physical);
}

// A block's bytes for zeroing, through the kernel's direct map.
static void *reachPhysical(void *context, uint64_t physical) {
    (void)context;
    return directMapAddress(physical);
}

// A free of memory the buddy did not hand out, or twice: memory is corrupt, or soon will be.
static void panicOnBadFree(void *context, uint64_t physical, unsigned order, enum BuddyBadFree why) {
    (void)context;
    panic("bad free of the block at %llx, order %u: %s", (unsigned long long)physical, order, buddyBadFreeName(why));
}

// A page cache, slab magazines and lock queue nodes a core, for every core counted (smp/cores.h), made before the
// buddy: arrays, not per-core data, as other cores reach them (a lock's queue, a drain).
static struct BuddyCache *pageCaches;
static struct SlabMagazines *slabMagazines;

// Room from the early allocator, whole pages, zeroed, reached through the kernel's direct map; panics without it.
static void *takeCoreRoom(size_t size) {
    uint64_t bytes = pageUp(size);
    uint64_t physical = 0;
    int error = earlyMemoryAllocate(&earlyMemory, bytes, PAGE_SIZE, &physical);
    if (error != 0) {
        panic("no room for %u cores' caches (error %d)", smpCores.possible, error);
    }
    void *room = directMapAddress(physical);
    memset(room, 0, bytes);
    return room;
}

static void makeCoreRoom(void) {
    unsigned cores = smpCores.possible;
    pageCaches = takeCoreRoom(cores * sizeof(struct BuddyCache));
    slabMagazines = takeCoreRoom(cores * sizeof(struct SlabMagazines));
    struct SpinNodes *nodes = takeCoreRoom(cores * sizeof(struct SpinNodes));
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = cores, .thisCore = thisCoreNumber});
}

static unsigned runningCore(void *context) {
    (void)context;
    return thisCoreNumber();
}

// What the early allocator left goes to the buddy; the early allocator then hands out nothing more.
static void startBuddy(const struct BootInfo *info, struct Buddy *buddy, struct Page *pages) {
    const struct BuddySetup setup = {
        .pages = pages,
        .records = pageArrayRecords(info->memoryRegions, info->memoryRegionCount),
        .reach = reachPhysical,
        .badFree = panicOnBadFree,
        .zeroEverything = buddyInitOnAlloc(),
        .caches = pageCaches,
        .cacheCount = smpCores.possible,
        .core = runningCore,
        .cacheBatch = buddyCacheBatch(),
        .cacheHigh = buddyCacheHigh(),
        .cores = smpCores.started,
    };
    buddyInit(buddy, &setup);
    struct PhysicalRange range = {};
    for (uint64_t from = 0; earlyMemoryNextFree(&earlyMemory, from, &range); from = range.base + range.size) {
        buddyAdd(buddy, range.base, range.base + range.size);
    }
    earlyMemoryClose(&earlyMemory);
}

// The loader's reclaimable memory to the buddy: on the kernel's own tables and stack, with the hand-over copied, none
// of it is read again. Returns its bytes.
static uint64_t reclaimLoaderMemory(const struct BootInfo *info, struct Buddy *buddy) {
    uint64_t bytes = 0;
    for (size_t index = 0; index < info->memoryRegionCount; index++) {
        const struct BootMemoryRegion *region = &info->memoryRegions[index];
        if (region->type == BOOT_MEMORY_LOADER_RECLAIMABLE) {
            buddyAdd(buddy, region->base, region->base + region->length);
            bytes += region->length;
        }
    }
    return bytes;
}

void memoryReclaimLoader(const struct BootInfo *info, struct KernelMemory *memory) {
    uint64_t reclaimed = reclaimLoaderMemory(info, &memory->buddy);
    logInfo("loader memory: %llu KiB reclaimed", (unsigned long long)(reclaimed / BYTES_PER_KIB));
}

void memoryLogCaches(const struct KernelMemory *memory) {
    const struct Buddy *buddy = &memory->buddy;
    logInfo("page caches: a core holds up to %u pages below 4 GiB, %u above, moved %u and %u at a time; over %u core%s",
            buddy->cacheHigh[BUDDY_POOL_LOW], buddy->cacheHigh[BUDDY_POOL_HIGH], buddy->cacheBatch[BUDDY_POOL_LOW],
            buddy->cacheBatch[BUDDY_POOL_HIGH], buddy->setup.cores, buddy->setup.cores == 1 ? "" : "s");
}

// Read back: a page from the buddy holds what is written to it through the direct map, and its return restores the
// count.
static void checkBuddy(struct Buddy *buddy) {
    uint64_t freeBefore = buddyFreePages(buddy);
    uint64_t physical = 0;
    if (buddyAllocate(buddy, 0, 0, &physical) != 0) {
        panic("the buddy allocator has no free page");
    }
    volatile uint64_t *word = directMapAddress(physical);
    *word = physical ^ BUDDY_CHECK_PATTERN;
    if (*word != (physical ^ BUDDY_CHECK_PATTERN)) {
        panic("the buddy's page at %llx does not hold what was written", (unsigned long long)physical);
    }
    buddyFree(buddy, physical, 0);
    if (buddyFreePages(buddy) != freeBefore) {
        panic("the buddy's count is wrong after a page came back");
    }
}

// An address in the direct map, back to its physical address; anything else was never kmalloc's.
static bool directMapPhysical(void *context, const void *address, uint64_t *physical) {
    (void)context;
    uintptr_t virtual = (uintptr_t)address;
    uint64_t start = kernelLayout.directMapStart;
    if (virtual < start || virtual - start >= kernelLayout.directMapSize) {
        return false;
    }
    *physical = virtual - start;
    return true;
}

static void panicOnBadKfree(void *context, const void *address, enum SlabBadFree why) {
    (void)context;
    panic("bad kfree of %p: %s", address, slabBadFreeName(why));
}

static void panicOnCorruptLink(void *context, const void *slot, const void *link) {
    (void)context;
    panic("slab corrupt: the free slot at %p links to %p, no free slot of its slab", slot, link);
}

static struct Random *runningCoreRandom(void *context) {
    (void)context;
    return kernelRandom();
}

// The sizes the boot's check asks kmalloc for: every class's largest, and one past the largest class.
static constexpr size_t SLAB_CHECK_SIZES[] = {8, 16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048, 4096, 8192, 3 * 8192};

// Read back: a block of every class and a big one holds what is written to it; freed and the magazines drained,
// every slab goes back.
static void checkKmalloc(struct Slab *slab) {
    for (size_t index = 0; index < sizeof(SLAB_CHECK_SIZES) / sizeof(SLAB_CHECK_SIZES[0]); index++) {
        size_t size = SLAB_CHECK_SIZES[index];
        volatile unsigned char *bytes = kmalloc(size, GFP_KERNEL);
        if (bytes == nullptr) {
            panic("kmalloc of %zu bytes failed", size);
        }
        bytes[0] = (unsigned char)index;
        bytes[size - 1] = (unsigned char)~index;
        if (bytes[0] != (unsigned char)index || bytes[size - 1] != (unsigned char)~index) {
            panic("kmalloc's %zu bytes at %p do not hold what was written", size, (void *)bytes);
        }
        kfree((void *)bytes);
    }
    slabDrain(slab);
    if (slabPages(slab) != 0) {
        panic("the slab kept %llu pages after every block came back", (unsigned long long)slabPages(slab));
    }
}

// Each other core empties its own magazines, asked by the call-function interrupt (smp/kernel_call.h): without it,
// as with interrupts off, they keep them.
static void drainCall(void *slab) {
    slabDrainThisCore(slab);
}

static void drainOtherCores(void *context) {
    struct KernelMemory *memory = context;
    smpCallOthers(drainCall, &memory->slab);
}

// A slot taken and freed on the core running it, so its own magazine holds the rest of the fill; counted when it did.
static unsigned coresFilled;

static void fillOwnMagazine(void *) {
    void *slot = kmalloc(8, GFP_KERNEL);
    if (slot != nullptr) {
        kfree(slot);
        __atomic_add_fetch(&coresFilled, 1, __ATOMIC_RELAXED);
    }
}

void memoryCheckCoresDrain(struct KernelMemory *memory) {
    unsigned others = smpOnlineCount() - 1;
    coresFilled = 0;
    if (!smpCallOthers(fillOwnMagazine, nullptr)) {
        panic("slab: the other cores could not be asked to fill their magazines");
    }
    unsigned filled = __atomic_load_n(&coresFilled, __ATOMIC_RELAXED);
    uint64_t cached = slabCachedSlots(&memory->slab);
    if (filled != others || (others != 0 && cached == 0)) {
        panic("slab: %u of %u other cores filled their magazines, %llu slots cached", filled, others,
              (unsigned long long)cached);
    }
    slabDrain(&memory->slab);
    uint64_t left = slabCachedSlots(&memory->slab);
    if (left != 0) {
        panic("slab: %llu slots left in magazines after every core emptied its own", (unsigned long long)left);
    }
    logInfo("slab: %u other cores filled their magazines and emptied them when asked, none left", others);
}

// kmalloc on the buddy, its slabs sized by the cores counted, as SLUB by num_present_cpus.
static void startKmalloc(struct KernelMemory *memory) {
    const struct SlabSetup setup = {
        .buddy = &memory->buddy,
        .reach = reachPhysical,
        .physicalOf = directMapPhysical,
        .badFree = panicOnBadKfree,
        .corruptLink = panicOnCorruptLink,
        .random = runningCoreRandom,
        .zeroEverything = buddyInitOnAlloc(),
        .cores = smpCores.possible,
        .magazines = slabMagazines,
        .magazineCount = smpCores.possible,
        .core = runningCore,
        .drainOthers = drainOtherCores,
        .context = memory,
    };
    slabInit(&memory->slab, &setup);
    kmallocUse(&memory->slab);
    checkKmalloc(&memory->slab);
    const struct SlabCache *caches = memory->slab.caches;
    logInfo("slab: %u classes, %zu B to %zu B, slabs of up to %u pages, magazines of %u to %u slots; kmalloc checked",
            SLAB_CLASSES, (size_t)caches[0].size, SLAB_LARGEST_CLASS, 1u << SLAB_MAX_ORDER,
            caches[SLAB_CLASSES - 1].sheafCapacity, caches[0].sheafCapacity);
}

static struct VmallocRange *allocateVmallocRecord(void *context) {
    (void)context;
    return kmalloc(sizeof(struct VmallocRange), GFP_KERNEL);
}

static void freeVmallocRecord(void *context, struct VmallocRange *record) {
    (void)context;
    kfree(record);
}

static void panicOnBadVmallocFree(void *context, uint64_t address) {
    (void)context;
    panic("bad free of %llx in the vmalloc area: no range handed out starts there", (unsigned long long)address);
}

// A waiting range's pages back after the purge's flush: vmalloc's buffers; a device's mapping holds none.
static uint64_t giveBackWaiting(void *context, enum VmallocUse use, void *owner) {
    struct KernelMemory *memory = context;
    return use == VMALLOC_USE_PAGES ? vmallocGiveBack(&memory->vmalloc, owner) : 0;
}

// Linux's lazy_max_pages, by the cores online now.
static uint64_t mostWaitingForCores(void *context) {
    (void)context;
    return vmallocWaitingMost(smpOnlineCount());
}

// The buddy out of blocks: freed buffers waiting for their flush are purged first, unless it cannot reach the cores.
static struct BuddyReclaimer purger;

static uint64_t purgeWaiting(void *context) {
    struct KernelMemory *memory = context;
    return vmallocAreaPurge(&memory->vmallocArea);
}

// The vmalloc area's addresses, records from kmalloc, the boot's mappings handed to it. Read back: a 2 MiB range,
// aligned, reserved and released, restores the count.
static void startVmallocArea(struct KernelMemory *memory) {
    struct VmallocArea *area = &memory->vmallocArea;
    const struct VmallocSetup setup = {
        .start = kernelLayout.vmallocStart,
        .size = VMALLOC_SIZE,
        .allocateRecord = allocateVmallocRecord,
        .freeRecord = freeVmallocRecord,
        .badFree = panicOnBadVmallocFree,
        .tlb = &kernelTlb,
        .giveBack = giveBackWaiting,
        .waitingMost = mostWaitingForCores,
        .context = memory,
    };
    int error = vmallocAreaInit(area, &setup);
    if (error == 0) {
        error = ioMapUseArea(&ioMapArea, area, &memory->tables);
    }
    if (error != 0) {
        panic("vmalloc area not started (error %d)", error);
    }
    uint64_t taken = area->busyRanges;
    uint64_t freeBefore = area->freeBytes;
    uint64_t address = 0;
    if (vmallocAreaReserve(area, PAGE_SIZE_2M, PAGE_SIZE_2M, 0, &address) != 0 || address % PAGE_SIZE_2M != 0 ||
        vmallocAreaRelease(area, address) != PAGE_SIZE_2M || area->freeBytes != freeBefore) {
        panic("the vmalloc area's count is wrong after a range came back");
    }
    logInfo("vmalloc area: %llu TiB, %llu mapping%s of the boot's taken over, %llu KiB in use",
            (unsigned long long)(VMALLOC_SIZE >> 40), (unsigned long long)taken, taken == 1 ? "" : "s",
            (unsigned long long)((VMALLOC_SIZE - area->freeBytes) / BYTES_PER_KIB));
}

// Table pages from the buddy once it is up, zeroed, reached through the direct map; the ones held counted, as
// unmapping keeps them until a huge page replaces one.
static uint64_t tablePagesHeld;

// Linux's boot line and /proc/buddyinfo's lines for the pools that have memory, without the boot prefix, as Linux
// prints them. Formatted under the buddy's lock, so the counts agree; logged after it.
void memoryLogStats(struct KernelMemory *memory) {
    const struct MemoryImageSizes image = {
        .code = (uintptr_t)kernelCodeEnd - (uintptr_t)kernelCodeStart,
        .rwdata = (uintptr_t)kernelBssStart - (uintptr_t)kernelDataStart,
        .rodata = (uintptr_t)kernelRodataEnd - (uintptr_t)kernelRodataStart,
        .bss = (uintptr_t)kernelBssEnd - (uintptr_t)kernelBssStart,
    };
    // Low memory first, as Linux lists DMA32 before Normal.
    static const enum BuddyPool pools[] = {BUDDY_POOL_LOW, BUDDY_POOL_HIGH};
    static constexpr size_t POOL_COUNT = sizeof(pools) / sizeof(pools[0]);
    // Room for the longer, the boot line's 130 or so characters.
    char lines[1 + POOL_COUNT][192] = {};
    struct Buddy *buddy = &memory->buddy;
    uint64_t flags = buddyStatsBegin(buddy);
    memoryStatsBootLine(buddy, memory->ramPages, &image, lines[0], sizeof(lines[0]));
    for (size_t index = 0; index < POOL_COUNT; index++) {
        if (buddyManagedPages(buddy, pools[index]) != 0) {
            memoryStatsBuddyInfo(buddy, pools[index], lines[1 + index], sizeof(lines[0]));
        }
    }
    buddyStatsEnd(buddy, flags);
    for (size_t index = 0; index < 1 + POOL_COUNT; index++) {
        if (lines[index][0] != '\0') {
            logWrite(LOG_INFO, "%s", lines[index]);
        }
    }
}

// Counted atomically: address spaces make and free tables on every core.
static int allocateTablePage(void *context, uint64_t *physical) {
    int error = buddyAllocate(context, 0, BUDDY_ZERO, physical);
    __atomic_add_fetch(&tablePagesHeld, error == 0, __ATOMIC_RELAXED);
    return error;
}

// Below 4 GiB, for a table a 32-bit CR3 names (smp/trampoline.h).
static int allocateLowTablePage(void *context, uint64_t *physical) {
    int error = buddyAllocate(context, 0, BUDDY_LOW | BUDDY_ZERO, physical);
    __atomic_add_fetch(&tablePagesHeld, error == 0, __ATOMIC_RELAXED);
    return error;
}

// An early table handed over as new RAM was never counted.
static void freeTablePage(void *context, uint64_t physical) {
    if (!buddyFreeTablePage(context, physical)) {
        __atomic_sub_fetch(&tablePagesHeld, 1, __ATOMIC_RELAXED);
    }
}

// Two pages, aligned to their size as every block of the buddy's.
static int allocateTablePair(void *context, uint64_t *physical) {
    int error = buddyAllocate(context, 1, BUDDY_ZERO, physical);
    __atomic_add_fetch(&tablePagesHeld, error == 0 ? 2 : 0, __ATOMIC_RELAXED);
    return error;
}

static void freeTablePair(void *context, uint64_t physical) {
    buddyFree(context, physical, 1);
    __atomic_sub_fetch(&tablePagesHeld, 2, __ATOMIC_RELAXED);
}

void memoryIsolateSpaces(struct KernelMemory *memory, uint64_t userRoot) {
    memory->spaceTables.allocatePair = allocateTablePair;
    memory->spaceTables.freePair = freeTablePair;
    memory->spaces.userRoot = userRoot;
}

// User memory: a zeroed page from the buddy, not a table.
static int allocateUserPage(void *context, uint64_t *physical) {
    return buddyAllocate(context, 0, BUDDY_ZERO, physical);
}

static void freeUserPage(void *context, uint64_t physical) {
    buddyFree(context, physical, 0);
}

static unsigned spacesAlive;

// The cores' bits right after the struct, one allocation, as Linux's mm_struct ends in its cpumask.
static struct AddressSpace *allocateSpace(void *) {
    size_t coreWords = bitmapWords(smpCores.possible);
    struct AddressSpace *space = kzalloc(sizeof(*space) + coreWords * sizeof(uint64_t), GFP_KERNEL);
    if (space == nullptr) {
        return nullptr;
    }
    space->cores = (uint64_t *)(space + 1);
    __atomic_add_fetch(&spacesAlive, 1, __ATOMIC_RELAXED);
    return space;
}

static void leaveCores(void *, struct AddressSpace *space) {
    schedLeaveSpace(space);
}

static void freeSpace(void *, struct AddressSpace *space) {
    __atomic_sub_fetch(&spacesAlive, 1, __ATOMIC_RELAXED);
    kfree(space);
}

static struct Region *allocateRegion(void *) {
    return kmalloc(sizeof(struct Region), GFP_KERNEL);
}

static void freeRegion(void *, struct Region *region) {
    kfree(region);
}

// The running core's generator takes interrupts off while it is used (random/kernel_random.h).
static uint64_t randomWord(void *) {
    uint64_t word = 0;
    uint64_t flags = cpuInterruptsSave();
    randomBytes(kernelRandom(), &word, sizeof word);
    cpuInterruptsRestore(flags);
    return word;
}

// Linux's totalram_pages, read without the lock as Linux reads its atomic.
static uint64_t totalUserPages(void *context) {
    const struct Buddy *buddy = context;
    return buddyManagedPages(buddy, BUDDY_POOL_HIGH) + buddyManagedPages(buddy, BUDDY_POOL_LOW);
}

// Linux's refcount warning, once a boot, as the scheduler's.
static void spaceReferenceBroken(void *, struct AddressSpace *space, const char *problem) {
    static bool warned;
    if (!__atomic_exchange_n(&warned, true, __ATOMIC_RELAXED)) {
        logWarning("refcount_t: %s (address space %p)", problem, (void *)space);
    }
}

static struct ResourceLimit runningLimit(void *, enum LimitedResource resource) {
    return processLimit(resource);
}

// Linux's words, once a boot, from may_expand_vm.
static void dataLimitPassed(void *, uint64_t dataBytes, uint64_t limit) {
    static bool warned;
    if (!__atomic_exchange_n(&warned, true, __ATOMIC_RELAXED)) {
        logWarning("%s (%u): VmData %llu exceed data ulimit %llu. Update limits%s.", currentThread()->name,
                   currentThread()->id, (unsigned long long)dataBytes, (unsigned long long)limit,
                   addressSpaceIgnoreDataLimit() ? "" : " or use boot option ignore_rlimit_data");
    }
}

unsigned memorySpacesAlive(void) {
    return __atomic_load_n(&spacesAlive, __ATOMIC_RELAXED);
}

// What virtual is mapped to in the kernel's tables; the kernel panics when nothing is.
static struct PageTranslation translatedAt(const struct KernelMemory *memory, uint64_t virtual) {
    struct PageTranslation translation = {};
    if (pageTableTranslate(&memory->tables, memory->pageTable, virtual, &translation) != 0) {
        panic("nothing mapped at %llx", (unsigned long long)virtual);
    }
    return translation;
}

// The word every core reads at the check's page, and the cores that read one other than the one expected.
static volatile uint64_t *checkWord;
static uint64_t checkExpected;
static unsigned checkStale;

static void readCheckWord(void *) {
    if (*checkWord != checkExpected) {
        __atomic_add_fetch(&checkStale, 1, __ATOMIC_RELAXED);
    }
}

// Every core reads the check's word, so each TLB holds the page's entry, and counts itself if it reads another
// value; with others false, this core alone, before they start. Panics when they cannot be asked.
static unsigned readOnCores(uint64_t expected, bool others) {
    checkExpected = expected;
    checkStale = 0;
    readCheckWord(nullptr);
    if (others && !smpCallOthers(readCheckWord, nullptr)) {
        panic("TLB: the other cores could not be asked to read the check's page");
    }
    return __atomic_load_n(&checkStale, __ATOMIC_RELAXED);
}

// One page of a range points first at a page holding before, which a read on each core puts in its TLB; then,
// remapped, at one holding after, flushed over size bytes: a read on each must see after, as a TLB keeps the old entry
// until flushed (QEMU's too). With others, the other cores read too. Panics otherwise.
static void checkRemapSeen(struct KernelMemory *memory, uint64_t virtual, uint64_t size, uint64_t before,
                           uint64_t after, bool others) {
    const uint64_t flags = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;
    checkWord = (volatile uint64_t *)virtual;
    if (pageTableMap(&memory->tables, memory->pageTable, virtual, before, PAGE_SIZE, flags, PAGE_SIZE) != 0 ||
        readOnCores(before, others) != 0) {
        panic("the TLB check's page not mapped at %llx", (unsigned long long)virtual);
    }
    if (pageTableUnmap(&memory->tables, memory->pageTable, virtual, PAGE_SIZE) != 0 ||
        pageTableMap(&memory->tables, memory->pageTable, virtual, after, PAGE_SIZE, flags, PAGE_SIZE) != 0) {
        panic("the TLB check's page not remapped at %llx", (unsigned long long)virtual);
    }
    tlbFlushKernelRange(&kernelTlb, virtual, size);
    unsigned stale = readOnCores(after, others);
    if (stale != 0) {
        uint64_t pages = size / PAGE_SIZE;
        panic("the TLB kept a page's old entry on %u core%s after a flush of %llu page%s", stale, stale == 1 ? "" : "s",
              (unsigned long long)pages, pages == 1 ? "" : "s");
    }
    pageTableUnmap(&memory->tables, memory->pageTable, virtual, PAGE_SIZE);
    tlbFlushKernelRange(&kernelTlb, virtual, PAGE_SIZE);
}

// Both flushes checked: a page by itself, and a range past the ceiling flushed whole. Two pages from the buddy, each
// holding its own physical address. With others, on every core.
static void checkTlbFlushOn(struct KernelMemory *memory, bool others) {
    uint64_t pages[2] = {};
    for (unsigned index = 0; index < 2; index++) {
        if (buddyAllocate(&memory->buddy, 0, 0, &pages[index]) != 0) {
            panic("no page for the TLB check");
        }
        *(volatile uint64_t *)directMapAddress(pages[index]) = pages[index];
    }
    const uint64_t wholeFlush = (TLB_SINGLE_PAGE_FLUSH_CEILING + 1) * PAGE_SIZE;
    uint64_t virtual = 0;
    if (vmallocAreaReserve(&memory->vmallocArea, wholeFlush, PAGE_SIZE, 0, &virtual) != 0) {
        panic("no range for the TLB check");
    }
    checkRemapSeen(memory, virtual, PAGE_SIZE, pages[0], pages[1], others);
    checkRemapSeen(memory, virtual, wholeFlush, pages[1], pages[0], others);
    vmallocAreaRelease(&memory->vmallocArea, virtual);
    buddyFree(&memory->buddy, pages[0], 0);
    buddyFree(&memory->buddy, pages[1], 0);
}

static void checkTlbFlush(struct KernelMemory *memory) {
    checkTlbFlushOn(memory, false);
    logInfo("TLB: flushed a page at a time up to %llu pages, whole above; both checked",
            (unsigned long long)TLB_SINGLE_PAGE_FLUSH_CEILING);
    if (kernelTlb.broadcastMost != 0) {
        logInfo("TLB: flushes reach every core by INVLPGB, %llu pages at most each%s",
                (unsigned long long)kernelTlb.broadcastMost, syncTwice ? ", TLBSYNC twice (erratum 1718)" : "");
    } else {
        logInfo("TLB: flushes reach the other cores by the call-function interrupt");
    }
}

// A buffer for each online core but this one, by core number, each freed by its own core in the call-function
// interrupt's handler, with interrupts off.
static void **coreBuffers;

static void freeOwnBuffer(void *) {
    vfree(coreBuffers[thisCoreNumber()]);
    coreBuffers[thisCoreNumber()] = nullptr;
}

// The buffers made: one a page for each online core but this one.
static unsigned makeCoreBuffers(struct SmpCoresKnown known) {
    coreBuffers = kzalloc(known.possible * sizeof(*coreBuffers), GFP_KERNEL);
    if (coreBuffers == nullptr) {
        panic("vmalloc: no room to name a buffer a core");
    }
    unsigned made = 0;
    for (unsigned core = 0; core < known.possible; core++) {
        if (core == thisCoreNumber() || !bitmapTest(known.online, core)) {
            continue;
        }
        coreBuffers[core] = vmalloc(PAGE_SIZE);
        if (coreBuffers[core] == nullptr) {
            panic("vmalloc: no buffer for CPU %u to free in its interrupt handler", core);
        }
        made++;
    }
    return made;
}

void memoryCheckCoresFreeInInterrupts(struct KernelMemory *memory) {
    struct VmallocArea *area = &memory->vmallocArea;
    struct SmpCoresKnown known = smpCoresKnown();
    if (known.possible == 0) {
        return;
    }
    vmallocAreaPurge(area);
    uint64_t freeBefore = buddyFreePages(&memory->buddy);
    unsigned others = makeCoreBuffers(known);
    if (!smpCallOthers(freeOwnBuffer, nullptr)) {
        panic("vmalloc: the other cores could not be asked to free their buffers");
    }
    kfree(coreBuffers);
    uint64_t waiting = area->waitingRanges;
    // With interrupts off and no INVLPGB the purge cannot reach the others: it must leave everything waiting.
    cpuInterruptsOff();
    uint64_t purgedOff = vmallocAreaPurge(area);
    cpuInterruptsOn();
    bool unreachable = kernelTlb.broadcastMost == 0 && others > 0;
    uint64_t purged = unreachable ? vmallocAreaPurge(area) : purgedOff;
    bool wrong = waiting != others || (unreachable && purgedOff != 0) || purged != others;
    if (wrong || area->waitingRanges != 0 || buddyFreePages(&memory->buddy) < freeBefore) {
        panic("vmalloc: %llu of %u frees in interrupt handlers waited; purged %llu pages, interrupts off, %llu on",
              (unsigned long long)waiting, others, (unsigned long long)purgedOff, (unsigned long long)purged);
    }
    logInfo("vmalloc: %u buffers freed in the other cores' interrupt handlers waited, then one purge gave them back",
            others);
}

void memoryCheckCoresFlush(struct KernelMemory *memory) {
    checkTlbFlushOn(memory, true);
    unsigned cores = smpOnlineCount();
    logInfo("TLB: a remapped page seen anew on %u core%s after a flush of one page, and of all", cores,
            cores == 1 ? "" : "s");
}

static void *allocatePageList(void *context, size_t bytes) {
    (void)context;
    return kmalloc(bytes, GFP_KERNEL);
}

static void freePageList(void *context, void *list) {
    (void)context;
    kfree(list);
}

static void panicOnBadVfree(void *context, const void *address) {
    (void)context;
    panic("bad vfree of %p: not a buffer vmalloc handed out", address);
}

// vmalloc on the kernel's tables. Read back: a zeroed buffer of 2 MiB and a page lies in a huge page and a small one,
// holds what is written to it, and freed gives back every page and its range.
static void startVmalloc(struct KernelMemory *memory) {
    memory->vmalloc = (struct Vmalloc){
        .area = &memory->vmallocArea,
        .buddy = &memory->buddy,
        .tables = &memory->tables,
        .root = memory->pageTable,
        .allocateList = allocatePageList,
        .freeList = freePageList,
        .badFree = panicOnBadVfree,
    };
    vmallocUse(&memory->vmalloc);
    purger = (struct BuddyReclaimer){.reclaim = purgeWaiting, .context = memory};
    buddyAddReclaimer(&memory->buddy, &purger);
    // The page list and the range's record come from kmalloc, whose slab may keep a new slab's page; the tables made
    // stay after the unmap.
    uint64_t freePages = buddyFreePages(&memory->buddy) + slabPages(&memory->slab) + tablePagesHeld;
    uint64_t freeBytes = memory->vmallocArea.freeBytes;
    const size_t size = PAGE_SIZE_2M + PAGE_SIZE;
    volatile uint64_t *words = vzalloc(size);
    if (words == nullptr) {
        panic("vzalloc of %zu bytes failed", size);
    }
    const struct PageTranslation big = translatedAt(memory, (uintptr_t)words);
    const struct PageTranslation small = translatedAt(memory, (uintptr_t)words + PAGE_SIZE_2M);
    size_t last = size / sizeof(uint64_t) - 1;
    if (big.pageSize != PAGE_SIZE_2M || small.pageSize != PAGE_SIZE || words[0] != 0 || words[last] != 0) {
        panic("vzalloc's buffer at %p not in a huge page and a small one, zeroed", (void *)words);
    }
    words[0] = BUDDY_CHECK_PATTERN;
    words[last] = ~BUDDY_CHECK_PATTERN;
    if (words[0] != BUDDY_CHECK_PATTERN || words[last] != ~BUDDY_CHECK_PATTERN) {
        panic("vzalloc's buffer at %p does not hold what was written", (void *)words);
    }
    vfree((void *)words);
    const uint64_t pages = size / PAGE_SIZE;
    if (memory->vmallocArea.waitingPages != pages || vmallocAreaPurge(&memory->vmallocArea) != pages) {
        panic("vfree's %llu pages did not wait for the purge, or the purge gave back other than them",
              (unsigned long long)pages);
    }
    uint64_t freeAfter = buddyFreePages(&memory->buddy) + slabPages(&memory->slab) + tablePagesHeld;
    if (freeAfter != freePages || memory->vmallocArea.freeBytes != freeBytes) {
        panic("after vfree %llu pages free or kept, %llu before; the vmalloc area %llu bytes free, %llu before",
              (unsigned long long)freeAfter, (unsigned long long)freePages,
              (unsigned long long)memory->vmallocArea.freeBytes, (unsigned long long)freeBytes);
    }
    // clang-format off: it splits adjacent string literals mid-word.
    logInfo("vmalloc: 2 MiB pages where they fit, 4 KiB the rest; vzalloc, vfree and the purge checked; "
            "freed ranges wait for up to %llu pages",
            (unsigned long long)vmallocWaitingMost(smpOnlineCount()));
    // clang-format on
}

// The screen's first page mapped again, write-combining as its first mapping is, then taken back: unmapped, its range
// free again. It runs before ACPI maps anything, so without a screen there is no device memory to check it on.
static void checkIoUnmap(struct KernelMemory *memory) {
    if (memory->framebuffer == nullptr) {
        return;
    }
    uint64_t physical = translatedAt(memory, (uintptr_t)memory->framebuffer).physical;
    uint64_t freeBytes = memory->vmallocArea.freeBytes;
    void *address = nullptr;
    if (ioMap(&ioMapArea, physical, PAGE_SIZE, PAGE_TYPE_WRITE_COMBINING | PAGE_WRITE, &address) != 0 ||
        translatedAt(memory, (uintptr_t)address).physical != physical) {
        panic("the screen's first page not mapped a second time");
    }
    ioUnmap(&ioMapArea, address);
    struct PageTranslation translation = {};
    uint64_t waiting = memory->vmallocArea.waitingRanges;
    vmallocAreaPurge(&memory->vmallocArea);
    if (pageTableTranslate(&memory->tables, memory->pageTable, (uintptr_t)address, &translation) != -EFAULT ||
        waiting != 1 || memory->vmallocArea.freeBytes != freeBytes) {
        panic("after ioUnmap the page at %p is still mapped or its range in use", address);
    }
    logInfo("ioUnmap: a second mapping of the screen's page taken back, checked");
}

void memoryStartPages(const struct BootInfo *info, struct KernelMemory *memory) {
    const struct PageArrayMemory arrayMemory = {.allocate = allocateArrayPage, .context = &earlyMemory};
    uint64_t mappedBytes = 0;
    int error = pageArrayMap(&earlyTableMemory, memory->pageTable, &arrayMemory, kernelLayout.pageArrayStart,
                             info->memoryRegions, info->memoryRegionCount, &mappedBytes);
    if (error != 0) {
        panic("per-page array not mapped (error %d)", error);
    }
    struct Page *pages = (struct Page *)kernelLayout.pageArrayStart;
    uint64_t ramPages = pageArrayInit(pages, info->memoryRegions, info->memoryRegionCount);
    // Read back: the kernel's own first page is RAM, so its record is mapped and reserved.
    if (pages[info->kernelPhysicalBase / PAGE_SIZE].state != PAGE_RESERVED) {
        panic("the per-page array has no record of the kernel's first page");
    }
    logInfo("page array: %llu KiB for %llu MiB of RAM, %zu B a page", (unsigned long long)(mappedBytes / BYTES_PER_KIB),
            (unsigned long long)(ramPages * PAGE_SIZE / BYTES_PER_MIB), sizeof(struct Page));
    makeCoreRoom();
    startBuddy(info, &memory->buddy, pages);
    checkBuddy(&memory->buddy);
    logInfo("buddy: %llu MiB free, %llu MiB of it below 4 GiB; %llu pages in the cores' caches",
            (unsigned long long)(buddyFreePages(&memory->buddy) * PAGE_SIZE / BYTES_PER_MIB),
            (unsigned long long)(buddyFreeLowPages(&memory->buddy) * PAGE_SIZE / BYTES_PER_MIB),
            (unsigned long long)buddyCachedPages(&memory->buddy));
    memory->ramPages = ramPages;
    memoryLogStats(memory);
    memory->tables = (struct PageTableMemory){
        .allocate = allocateTablePage, .reach = reachPhysical, .free = freeTablePage, .context = &memory->buddy};
    memory->tables.dropped = earlyTableMemory.dropped;
    memory->lowTables = memory->tables;
    memory->lowTables.allocate = allocateLowTablePage;
    startKmalloc(memory);
    startVmallocArea(memory);
    checkTlbFlush(memory);
    startVmalloc(memory);
    checkIoUnmap(memory);
    memory->userPages = (struct PageTableMemory){
        .allocate = allocateUserPage, .reach = reachPhysical, .free = freeUserPage, .context = &memory->buddy};
    uint64_t zeroPage = 0;
    if (buddyAllocate(&memory->buddy, 0, BUDDY_ZERO, &zeroPage) != 0) {
        panic("no zero page for user memory");
    }
    memory->spaceTables = memory->tables;
    memory->spaces = (struct AddressSpaceMemory){
        .tables = &memory->spaceTables,
        .kernelRoot = memory->pageTable,
        .pages = &memory->userPages,
        .allocate = allocateSpace,
        .free = freeSpace,
        .allocateRegion = allocateRegion,
        .freeRegion = freeRegion,
        .referenceBroken = spaceReferenceBroken,
        .zeroPage = zeroPage,
        .kernelImage = {.base = imagePhysical(info, (uintptr_t)kernelCodeStart),
                        .size = (uint64_t)(kernelDataEnd - kernelCodeStart)},
        .flush = flushSpace,
        .leaveCores = leaveCores,
        .stackGuardGap = addressSpaceStackGuardGap(),
        .mmapMinAddress = addressSpaceMmapMinAddress(),
        .maxMapCount = addressSpaceMaxMapCount(),
        .totalPages = totalUserPages,
        .random = randomWord,
        .limit = runningLimit,
        .dataLimitPassed = dataLimitPassed,
        .ignoreDataLimit = addressSpaceIgnoreDataLimit(),
        .context = &memory->buddy,
    };
}

void memoryProtectAfterInit(const struct BootInfo *info, struct KernelMemory *memory) {
    uintptr_t start = (uintptr_t)kernelDataStart;
    uint64_t size = (uintptr_t)kernelRoAfterInitEnd - start;
    memoryWriteProtect(memory, start, size, "data read-only after init");
    expectMapped(&memory->tables, memory->pageTable, start, imagePhysical(info, start), PAGE_WRITE | PAGE_NO_EXECUTE,
                 PAGE_NO_EXECUTE, "the data read-only after init");
    // The direct map shows the same memory, as Linux's set_memory_ro follows its alias: writable there, the code
    // could still be rewritten.
    struct DirectMapApart image = imageReadOnly(info);
    memoryWriteProtect(memory, (uintptr_t)directMapAddress(image.base), image.end - image.base,
                       "the direct map's view of the kernel");
    for (uint64_t physical = image.base; physical < image.end; physical += PAGE_SIZE) {
        expectMapped(&memory->tables, memory->pageTable, (uintptr_t)directMapAddress(physical), physical,
                     PAGE_WRITE | PAGE_NO_EXECUTE, PAGE_NO_EXECUTE, "the direct map's view of the kernel");
    }
    logInfo("read-only after init: %llu KiB write-protected, and %llu KiB of the kernel in the direct map",
            (unsigned long long)(size / BYTES_PER_KIB), (unsigned long long)((image.end - image.base) / BYTES_PER_KIB));
}

void memoryWriteProtect(struct KernelMemory *memory, uintptr_t start, uint64_t size, const char *what) {
    int error = pageTableChange(&memory->tables, memory->pageTable, start, size, 0, PAGE_WRITE);
    if (error != 0) {
        panic("%s not write-protected (error %d)", what, error);
    }
    tlbFlushKernelRange(&kernelTlb, start, size);
}

void memoryLogSwitch(const struct KernelMemory *memory) {
    const char *pcid = !memory->pcid ? "" : pcidCpu.invpcid ? ", PCID, INVPCID" : ", PCID";
    logInfo("page tables: switched; no-execute, write protection%s%s%s%s%s on",
            memory->globalPages ? ", global pages" : "", memory->smep ? ", SMEP" : "", memory->smap ? ", SMAP" : "",
            memory->umip ? ", UMIP" : "", pcid);
}
