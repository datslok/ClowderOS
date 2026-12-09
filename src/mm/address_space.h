// An address space: the page tables a process's code runs in, the kernel's half shared with every other
// (docs/research/USER_MODE.md), the page-table part of Linux's mm_struct. Its top-level table copies the kernel's 256
// upper entries, which never change after boot (pageTablePrepareTop), so the copy never goes stale. Its memory goes
// with its last thread (Linux's mm_users); a core keeps the one it last loaded while kernel threads run (the
// scheduler's lazy switch), holding the root and struct (mm_count) until it loads another or is sent off at that
// last thread's exit. Pure: tables, pages and the struct come through the caller's hooks, so the Windows tests run it
// on a buffer.
#pragma once

#include "arch/rwsem.h"
#include "lib/rbtree.h"
#include "lib/refcount.h"
#include "lib/resource_limit.h"
#include "mm/page_table.h"
#include "settings/settings.h"

#include <stdint.h>

struct AddressSpace;

// A region's flags, Linux's vm_flags with Linux's values (include/linux/mm.h), so /proc's maps can show them as
// Linux's: what user code may do there, whether a fault just below grows it down, as a stack, and what madvise and
// mmap asked for.
enum RegionFlags : uint64_t {
    REGION_READ = 0x1,
    REGION_WRITE = 0x2,
    REGION_EXEC = 0x4,
    // A MAP_SHARED mapping (VM_SHARED): private memory until fork, but its pages are never dropped by MADV_DONTNEED.
    REGION_SHARED = 0x8,
    REGION_GROWS_DOWN = 0x100,
    // mlock's (VM_LOCKED), its pages counted in locked_vm; nothing is reclaimed yet, so it keeps them only once reclaim
    // comes. With REGION_LOCK_ON_FAULT (VM_LOCKONFAULT, mlock2's MLOCK_ONFAULT) no populate faults them in.
    REGION_LOCKED = 0x2000,
    // madvise's, for files to read ahead by: VM_SEQ_READ, VM_RAND_READ.
    REGION_SEQUENTIAL_READ = 0x8000,
    REGION_RANDOM_READ = 0x10000,
    // Not in a fork's child (VM_DONTCOPY).
    REGION_DONT_COPY = 0x20000,
    // A special mapping's (VM_DONTEXPAND): never grown, never merged.
    REGION_DONT_EXPAND = 0x40000,
    REGION_LOCK_ON_FAULT = 0x80000,
    // Charged by the overcommit guess when it was mapped or made writable (VM_ACCOUNT); never to be (VM_NORESERVE).
    REGION_ACCOUNT = 0x100000,
    REGION_NO_RESERVE = 0x200000,
    // Zeroed in a fork's child; left out of a core dump.
    REGION_WIPE_ON_FORK = 0x2000000,
    REGION_DONT_DUMP = 0x4000000,
    // MAP_DROPPABLE: its pages may go when memory runs short (VM_DROPPABLE).
    REGION_DROPPABLE = 0x10000000000,
};

// Linux's VM_ACCESS_FLAGS: a region without any is PROT_NONE.
static constexpr enum RegionFlags REGION_ACCESS = REGION_READ | REGION_WRITE | REGION_EXEC;
// Linux's VM_LOCKED_MASK.
static constexpr enum RegionFlags REGION_LOCK_FLAGS = REGION_LOCKED | REGION_LOCK_ON_FAULT;

// Pages of the kernel's image every program shares, Linux's vm_special_mapping: the vDSO and its data
// (docs/architecture/vdso.md). A program writing to one, where it may, gets a copy of its own.
struct SpecialMapping {
    // As /proc's maps will show it.
    const char *name;
    uint64_t physical;
    uint64_t size;
    // The region's flags to start with, and the access mprotect may ever give it (Linux's VM_MAYREAD and its kin).
    enum RegionFlags flags;
    enum RegionFlags mayHave;
};

// A range of user space that is the program's memory, Linux's vm_area_struct: [start, end), page-aligned, never
// overlapping another of its space, with what user code may do there. In the space's red-black tree by address
// (docs/research/FAULTS.md for why not Linux's maple tree yet).
struct Region {
    struct RbNode node;
    uint64_t start;
    uint64_t end;
    // The end of the region below, 0 for the lowest; the free room from there to this one, a stack's guard gap taken
    // off (Linux's vma_compute_gap); and the largest such gap in this subtree, as Linux's rb_subtree_gap before 6.1,
    // so the gap search skips subtrees too full.
    uint64_t previousEnd;
    uint64_t gap;
    uint64_t largestGap;
    enum RegionFlags flags;
    // The kernel's pages this region shows, whole and in order, as it is never cut (Linux's special_mapping_split);
    // nullptr for the program's own memory.
    const struct SpecialMapping *special;
    // A page of its own was mapped here once, where Linux's region has an anon_vma: mprotect then keeps its charge.
    // Set by faults under the read lock, so written atomically.
    bool written;
};

struct AddressSpaceMemory {
    // The space's own tables; the kernel's top-level table, whose upper half each space copies.
    const struct PageTableMemory *tables;
    uint64_t kernelRoot;
    // With page-table isolation, tables making pairs: the table whose kernel half each space's user table copies
    // (mm/entry_area.h). 0 without.
    uint64_t userRoot;
    // User memory, a zeroed 4 KiB page at a time, as tables are: user code never sees what a page held before.
    const struct PageTableMemory *pages;
    // A zeroed struct, its cores pointing at a zeroed bit a possible core, nullptr when memory runs out; given back
    // once the space is freed.
    struct AddressSpace *(*allocate)(void *context);
    void (*free)(void *context, struct AddressSpace *space);
    // A region's record, nullptr when memory runs out; given back with its space.
    struct Region *(*allocateRegion)(void *context);
    void (*freeRegion)(void *context, struct Region *region);
    // A reference count misused, now saturated (lib/refcount.h), problem in Linux's words: the kernel warns.
    void (*referenceBroken)(void *context, struct AddressSpace *space, const char *problem);
    // Linux's empty_zero_page: one zeroed page every space maps read-only where user code read before it wrote. Never
    // written, never freed with a space.
    uint64_t zeroPage;
    // Where the kernel lies: a page of it in a space is a special mapping's, so never written, never freed either.
    struct PhysicalRange kernelImage;
    // space's TLB entries on this core, if it has space loaded, after present entries in [start, start + pages pages)
    // changed and the space's tlbGeneration was raised to generation; pages 0 for the whole space, past the ceiling of
    // pages flushed one at a time. Raised first, as Linux's inc_mm_tlb_gen: a thread moved to another core in between
    // is flushed there as its space is loaded. With freedTables (Linux's freed_tables), tables in the range were taken
    // out and are freed once this returns: every other core in space's cores is called too, lazy ones included, as a
    // core keeping the space loaded could read a reused page as a table while speculating; a lazy one leaves the space.
    void (*flush)(void *context, struct AddressSpace *space, uint64_t generation, uint64_t start, uint64_t pages,
                  bool freedTables);
    // Linux's flush for freed tables, to every core in space's cores (lazy ones too): each that has space loaded loads
    // the kernel's tables and drops its reference, as Linux's switch to init_mm; each clears its bit. Called at the
    // last user's put, before a table is freed: a core still pointing at the tables could read a reused page as one
    // while speculating. Interrupts on.
    void (*leaveCores)(void *context, struct AddressSpace *space);
    // Linux's stack_guard_gap, mmap_min_addr and max_map_count (addressSpaceSettings): how far a stack stays above the
    // region below it, the lowest address it grows to or a search returns, the most regions a space holds.
    uint64_t stackGuardGap;
    uint64_t mmapMinAddress;
    uint64_t maxMapCount;
    // Linux's totalram_pages: the pages of RAM the allocator manages, for mmap's overcommit guess.
    uint64_t (*totalPages)(void *context);
    // A random word, for an address chosen after the loader's (MAP_32BIT's start).
    uint64_t (*random)(void *context);
    // Linux's rlimit(): the running process's limit, whichever space is asked about.
    struct ResourceLimit (*limit)(void *context, enum LimitedResource resource);
    // A space's data would be dataBytes, over RLIMIT_DATA's limit: Linux warns once. Then refused, unless
    // ignoreDataLimit (Linux's ignore_rlimit_data).
    void (*dataLimitPassed)(void *context, uint64_t dataBytes, uint64_t limit);
    bool ignoreDataLimit;
    void *context;
};

// The pages in regions, touched or not: Linux's total_vm; data_vm, those in private writable regions that are no
// stack; locked_vm, those in locked regions. Kept where a region's edges or flags change, so every call keeps them.
struct PageCounts {
    uint64_t mapped;
    uint64_t data;
    uint64_t locked;
};

struct AddressSpace {
    // The top-level table's physical address, what CR3 takes; with page-table isolation the user's lies a page above.
    uint64_t root;
    // Linux's ctx_id: from 1 up, never used again, so TLB entries a core kept (arch/pcid.h) are never taken for a
    // later space's at the same address.
    uint64_t id;
    // Linux's mm_users: each thread in it; the last one's put frees the memory (addressSpacePut).
    struct Refcount users;
    // Linux's mm_count: the users together as one, and each core with it loaded; the last frees the root and struct.
    struct Refcount references;
    // Linux's mm_cpumask, a bit a possible core: set by a core loading it (the scheduler), kept when the core loads
    // another, as Linux's x86 keeps it (no write to a shared line at each switch), and cleared once the core is called
    // to leave it. So every core that may have it loaded is marked.
    uint64_t *cores;
    const struct AddressSpaceMemory *memory;
    // Linux's mm_struct fields the program loader sets (proc/exec.h) for brk and mmap: where mmap's top-down search
    // starts and where its bottom-up fallback does (mmap_legacy_base), and the break's start and end.
    uint64_t mmapBase;
    uint64_t mmapLegacyBase;
    uint64_t startBrk;
    uint64_t brk;
    // The program's data as Linux's loader marks it: the highest segment's start, the highest end of file bytes. brk
    // counts it against RLIMIT_DATA.
    uint64_t startData;
    uint64_t endData;
    // Linux's PF_RANDOMIZE, set by the loader: addresses chosen later (MAP_32BIT's) are randomized too.
    bool randomize;
    // Linux's def_flags: flags mmap and brk give each new region, the lock ones of mlockall's MCL_FUTURE (mm/mlock.h).
    // 0 in a new space: neither exec nor fork keeps them (VM_INIT_DEF_MASK holds only VM_NOHUGEPAGE).
    enum RegionFlags defaultFlags;
    // Linux's tlb_gen: raised each time present entries change, so a core that kept the space loaded while running
    // kernel threads, or its TLB entries while running others, flushes them before running it again (arch/pcid.h).
    uint64_t tlbGeneration;
    // The regions, by address, and how many: Linux's map_count.
    struct RbTree regions;
    uint64_t regionCount;
    struct PageCounts pageCounts;
    // Linux's hiwater_rss: the most pages held before the last time some went (addressSpacePeakPages).
    uint64_t peakPages;
    // Linux's get_mm_rss: the pages mapped, the zero page left out, PROT_NONE's and the special mappings' counted in.
    // Atomic, as faults share the lock; on the cache line of the lock's count, which each fault writes anyway, so
    // cores faulting together pass one line about, not two. Linux has a counter a core, its quick sum a guess.
    alignas(16) uint64_t heldPages;
    // Linux's mmap_lock: held for reading to look at the regions (a fault), for writing to change them (a stack
    // grown, mmap, brk); taken by the callers, never in here (sched/rwsem.h). A space no other thread can reach yet,
    // as exec's while it builds one, needs none: Linux takes it there only for its lock checker.
    struct RwSemaphore mmapLock;
};

// The page fault's outcome, Linux's SIGSEGV codes where it is refused: SEGV_MAPERR for no region there (a stack
// that may not grow to it too), SEGV_ACCERR for a region not allowing the access.
enum AddressSpaceFault {
    FAULT_HANDLED = 0,
    FAULT_MAP_ERROR = 1,
    FAULT_ACCESS_ERROR = 2,
    // No page or table to map: Linux's VM_FAULT_OOM.
    FAULT_OUT_OF_MEMORY = 3,
    // Below a stack region: to be grown with the lock held for writing (addressSpaceGrowStack), then faulted again.
    FAULT_GROW_STACK = 4,
};

extern const struct SettingsTable addressSpaceSettings;
// The settings' values, for the kernel's AddressSpaceMemory.
uint64_t addressSpaceStackGuardGap(void);
uint64_t addressSpaceMmapMinAddress(void);
uint64_t addressSpaceMaxMapCount(void);
bool addressSpaceIgnoreDataLimit(void);

// A new space with one user, the kernel half shared, no user page: 0, or -ENOMEM.
int addressSpaceCreate(const struct AddressSpaceMemory *memory, struct AddressSpace **space);

// Zeroed pages mapped at [virtual, virtual + size) for user code, with rights PAGE_WRITE and PAGE_NO_EXECUTE as
// asked; 4 KiB pages. 0; -EINVAL for addresses or a size not page-aligned, a range reaching USER_SPACE_END or
// wrapping, other bits in rights; -EEXIST over a page mapped; -ENOMEM. On an error the pages mapped before stay,
// freed with the space.
int addressSpaceMapZeroed(struct AddressSpace *space, uint64_t virtual, uint64_t size, uint64_t rights);

// size bytes copied to [virtual, virtual + size) through the kernel's view of the pages (pages->reach), so a page
// user code may only read or run is filled without ever being writable to it. 0; -EFAULT when a page in the range is
// not a mapped user page (the kernel's half included) or the range passes USER_SPACE_END: the pages before it keep
// what was copied. Costs the bytes and a page-table walk a page.
int addressSpaceCopyIn(struct AddressSpace *space, uint64_t virtual, const void *bytes, uint64_t size);
// A region at [start, start + size) with flags, no page mapped, merged with a neighbour it touches that has the same
// flags, as Linux's vma_merge_new_range (both, when it fills the gap between them). 0; -EINVAL for an address or size
// not page-aligned, a size of 0, a range reaching USER_SPACE_END or wrapping, other flags; -ENOMEM past maxMapCount
// (checked first, as Linux's do_mmap: regionCount > maxMapCount) or for no record; -EEXIST when it overlaps a
// region, as Linux's MAP_FIXED_NOREPLACE. O(log n), n the space's regions.
int addressSpaceAddRegion(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags);
// addressSpaceAddRegion, joining a region below only if it starts at joinFloor or above: brk's, whose heap joins
// only itself, never the bss under startBrk (do_brk_flags expands only vma_prev_limit's region).
int addressSpaceAddRegionAbove(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags,
                               uint64_t joinFloor);
// Linux's _install_special_mapping: special's pages as a region at start, mapped on first touch.
// addressSpaceAddRegion's errors and cost; no limit asked, as Linux. From then on cutting it is -EINVAL in every
// function here, nothing changed.
int addressSpaceAddSpecial(struct AddressSpace *space, uint64_t start, const struct SpecialMapping *special);
// Linux's may_expand_vm: whether pages more in a region with flags stay within RLIMIT_AS, and RLIMIT_DATA for data,
// counted from counts (the space's, or what an unmap to come will leave). A soft RLIMIT_DATA of 0 counts as its hard
// one, for Valgrind. The callers of the functions here ask it; only addressSpaceGrowStack asks itself.
bool addressSpaceMayExpand(const struct AddressSpace *space, struct PageCounts counts, enum RegionFlags flags,
                           uint64_t pages);
// The part of the space's counts within [start, end), page-aligned. O(log n), and the regions there.
struct PageCounts addressSpaceCountRange(const struct AddressSpace *space, uint64_t start, uint64_t end);
// Linux's find_vma: the region holding address, else the lowest above it, else nullptr. O(log n).
const struct Region *addressSpaceFindRegion(const struct AddressSpace *space, uint64_t address);

// Linux's mmap_region for anonymous memory, mmapLock held for writing: whatever lies in [start, start + size) unmapped
// (addressSpaceUnmap), then a region with flags added there, merged as addressSpaceAddRegion's. The record is had
// before anything is unmapped, so a failure changes nothing, where Linux 6.12 undoes its unmap (vms_abort_munmap_vmas).
// 0; addressSpaceAddRegion's -EINVAL; -ENOMEM, nothing changed, past maxMapCount, for no record, or for a region cut
// in two at maxMapCount. O(k log n) for k regions touched, and the pages and tables freed.
int addressSpaceMapRegion(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags);

// mmap's hint check (arch_get_unmapped_area's): no region, nor a stack's guard gap, reaches [start, start + length).
// O(log n).
bool addressSpaceRangeIsFree(const struct AddressSpace *space, uint64_t start, uint64_t length);

// Linux's vm_unmapped_area as it was before the maple tree (4.20's unmapped_area and unmapped_area_topdown): the
// lowest, or with topDown the highest, start where length bytes fit within [low, high) in a gap no region and no
// stack's guard gap reaches; low raised to mmapMinAddress. 0 and the start; -ENOMEM when none fits. length, low and
// high page-aligned. O(log n).
int addressSpaceFindGap(const struct AddressSpace *space, uint64_t length, uint64_t low, uint64_t high, bool topDown,
                        uint64_t *start);

// Linux's do_vmi_munmap, mmapLock held for writing: [start, start + size) taken out of every region, one cut at
// either edge, one cut in two when the range lies inside it; the pages there freed (never the zero page), and each
// table only the range used (free_pgtables, between the regions left either side), once this core's TLB is flushed
// and tlbGeneration raised for the cores that kept the space loaded; where tables go, those cores are called first
// (the flush's freedTables), so interrupts must be on. 0, also where nothing was; -EINVAL for a range as
// addressSpaceAddRegion refuses; -ENOMEM, nothing changed, when a region would be cut in two with regionCount at
// maxMapCount or no record. O(k log n) for k regions touched, and the pages and tables freed.
int addressSpaceUnmap(struct AddressSpace *space, uint64_t start, uint64_t size);

// Linux's zap_page_range_single, mmapLock held at least for reading, so faults elsewhere go on: the pages of [start,
// start + size) freed as addressSpaceUnmap's, after the flush, but the regions and the tables stay for the next touch.
// 0; -EINVAL for a range as addressSpaceAddRegion refuses. Costs the range's entries, a missing table one step.
int addressSpaceDropPages(struct AddressSpace *space, uint64_t start, uint64_t size);

// Linux's vma_modify_flags and change_protection, mmapLock held for writing: [start, start + size), inside one region,
// given flags. It is cut out of its region, or joins a neighbour it touches that has the same flags; its pages get the
// new rights (kept out of reach with no access, PAGE_NONE; writable at once, all but the zero page), the entries
// changed flushed from this core and tlbGeneration raised. 0; -EINVAL for a range as addressSpaceAddRegion refuses or
// not inside one region, or other flags; -ENOMEM, nothing changed, when the regions needed pass maxMapCount or no
// record. O(log n), and the range's entries when the access changes.
int addressSpaceProtect(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags);

// Linux's vma_merge_extend, mmapLock held for writing: the region ending at end grown up by size, joining one it then
// touches that has the same flags. No guard gap kept below a stack, nor maxMapCount looked at, as Linux's. 0, or
// nothing changed: -EINVAL for a range as addressSpaceAddRegion refuses or no region ending there; -EEXIST when a
// region is in the way. O(log n).
int addressSpaceExtend(struct AddressSpace *space, uint64_t end, uint64_t size);

// A range of a region to be somewhere else, at another size.
struct RegionMove {
    uint64_t from;
    uint64_t oldSize;
    uint64_t to;
    uint64_t newSize;
    // The old range stays a region, its pages gone and its lock taken off (MREMAP_DONTUNMAP); the sizes are then the
    // same.
    bool keepOld;
};

// Linux's move_vma, with mremap_to's unmaps, mmapLock held for writing: whatever lies in the new range unmapped; a
// region there with the old one's flags, merged as addressSpaceAddRegion's; the pages both sizes hold moved to it by
// their page-table entries (pageTableMove), this core's TLB flushed and tlbGeneration raised; the old range unmapped,
// with any pages past the new size. 0; -EINVAL for a range as addressSpaceAddRegion refuses, ranges overlapping, what
// moves not inside one region, or keepOld with two sizes; -ENOMEM for no record or table. Both are had first, so a
// failure changes nothing, where Linux 6.12 moves the pages back and has unmapped the new range. maxMapCount is the
// caller's to check: at most two regions more. O(k log n) for k regions touched, the entries or whole tables moved,
// and the pages and tables freed.
int addressSpaceMove(struct AddressSpace *space, const struct RegionMove *move);

// Linux's do_user_addr_fault after its oops checks, mmapLock held for reading, for a fault at address with the page
// fault's error code (arch/paging.h): the region holding it (FAULT_GROW_STACK below a stack region), the access
// checked as access_error, then do_anonymous_page: a read maps the zero page read-only, a write a new zeroed page; a
// write to the zero page replaces it with a new one, no copy (wp_page_copy), the old entry flushed here and
// tlbGeneration raised. A fault where a page with the rights is already mapped is handled (a stale TLB entry).
// O(log n), n the regions, and at most one page and the tables above it.
enum AddressSpaceFault addressSpaceFault(struct AddressSpace *space, uint64_t address, uint64_t errorCode);
// The same for a page touched on the program's behalf (a populate): *faults raised by one when it was handled, unless
// the page was there with the rights already, where Linux's __get_user_pages takes no fault.
enum AddressSpaceFault addressSpaceFaultIn(struct AddressSpace *space, uint64_t address, uint64_t errorCode,
                                           uint64_t *faults);

// Linux's get_mm_hiwater_rss: the most pages the space ever held at once. No lock needed.
uint64_t addressSpacePeakPages(const struct AddressSpace *space);

// Linux's expand_stack_locked, mmapLock held for writing: true when a region holds address, a stack region above it
// grown down to its page if need be (expand_downwards: not below mmapMinAddress, not within stackGuardGap of an
// accessible region below that does not grow down, not past the running process's RLIMIT_STACK or RLIMIT_AS, not by
// more than RAM). O(log n).
bool addressSpaceGrowStack(struct AddressSpace *space, uint64_t address);

// Linux's mmget and mmput: a user more or less. The last user's put is Linux's exit_mmap: the cores sent off the space
// (leaveCores), then its regions, the user half's pages and tables freed; the root and struct stay for whoever grabbed
// them. Interrupts on.
void addressSpaceGet(struct AddressSpace *space);
void addressSpacePut(struct AddressSpace *space);

// Linux's mmgrab and mmdrop: the struct and root held, the memory not. The last drop frees them; no core may have the
// space loaded by then, as a core's own grab keeps it.
void addressSpaceGrab(struct AddressSpace *space);
void addressSpaceDrop(struct AddressSpace *space);
