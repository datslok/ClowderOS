#include "proc/exec.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "mm/mmap.h"

// Linux's numbers for x86-64 with 4-level paging. TASK_SIZE and STACK_TOP: user space less its last page.
static constexpr uint64_t TASK_SIZE = USER_SPACE_END;
// STACK_RND_MASK: the stack top moves down by up to this many pages, 16 GiB.
static constexpr uint64_t STACK_RND_MASK = 0x3fffff;
// mmap_rnd_bits' default: mmap's base moves down by up to 2^28 pages, 1 TiB.
static constexpr unsigned MMAP_RND_BITS = 28;
// stack_guard_gap: 256 pages kept free below the stack.
static constexpr uint64_t STACK_GUARD_GAP = 256 * PAGE_SIZE;
// mmap_base's least and most gap below the stack: 128 MiB, 5/6 of user space.
static constexpr uint64_t GAP_MIN = 128 * 1024 * 1024;
static constexpr uint64_t GAP_MAX = TASK_SIZE / 6 * 5;
// mmap_min_addr's default: nothing is placed below 64 KiB.
static constexpr uint64_t MMAP_MIN_ADDR = 64 * 1024;
// ELF_ET_DYN_BASE: where a static-pie's break goes, two thirds of user space, not on a page.
static constexpr uint64_t ELF_ET_DYN_BASE = TASK_SIZE / 3 * 2;
// arch_randomize_brk's range.
static constexpr uint64_t BRK_RANGE = 1ull << 30;

// arch_rnd: the bases' random shift, mmap_rnd_bits of pages.
static uint64_t mmapShift(bool randomize, uint64_t word) {
    return randomize ? (word & ((1ull << MMAP_RND_BITS) - 1)) * PAGE_SIZE : 0;
}

// mmap_base: below the stack's limit, its randomization and its guard gap (a gap that would wrap stays as it is),
// kept between 128 MiB and 5/6 of user space, less the random shift.
static uint64_t mmapBase(uint64_t stackLimit, bool randomize, uint64_t shift) {
    uint64_t pad = (randomize ? STACK_RND_MASK * PAGE_SIZE : 0) + STACK_GUARD_GAP;
    uint64_t gap = stackLimit + pad > stackLimit ? stackLimit + pad : stackLimit;
    gap = gap < GAP_MIN ? GAP_MIN : gap > GAP_MAX ? GAP_MAX : gap;
    return pageUp(TASK_SIZE - gap - shift);
}

// randomize_stack_top, then setup_arg_pages' arch_align_stack (up to 8 KiB less, 16-aligned) and PAGE_ALIGN.
static uint64_t stackTop(bool randomize, uint64_t word, uint64_t alignWord) {
    uint64_t top = TASK_SIZE - (randomize ? (word & STACK_RND_MASK) * PAGE_SIZE : 0);
    top -= randomize ? alignWord % ELF_STACK_SHIFT_MAX : 0;
    return pageUp(top & ~15ull);
}

// Where an ET_DYN without a loader goes: load_elf_binary maps it at bias 0 without MAP_FIXED, so the top-down search
// puts its whole span (total_mapping_size, page-aligned) just below mmap's base, then rounds down to its alignment.
// Linux may also align a large file mapping to 2 MiB for huge pages; ours maps no file pages yet.
static int dynamicBias(const struct ElfProgram *program, uint64_t mmapBase, uint64_t *bias) {
    const struct ElfSegment *last = &program->segments[program->segmentCount - 1];
    uint64_t first = pageDown(program->segments[0].address);
    uint64_t span = pageUp(last->address + last->memorySize) - first;
    if (span > mmapBase) {
        return -ENOMEM;
    }
    uint64_t start = mmapBase - span;
    if (program->alignment > PAGE_SIZE) {
        start &= ~(program->alignment - 1);
    }
    if (start < MMAP_MIN_ADDR) {
        return -ENOMEM;
    }
    *bias = start - first;
    return 0;
}

// The break: the highest segment end, page-aligned; with randomization a page further (a static-pie's moved to
// ELF_ET_DYN_BASE, out of the mmap area), then up to 1 GiB on (arch_randomize_brk).
static uint64_t breakStart(const struct ElfProgram *program, uint64_t bias, bool randomize, uint64_t word) {
    uint64_t end = 0;
    for (size_t index = 0; index < program->segmentCount; index++) {
        const struct ElfSegment *segment = &program->segments[index];
        end = segment->address + segment->memorySize > end ? segment->address + segment->memorySize : end;
    }
    uint64_t brk = pageUp(end + bias);
    if (!randomize) {
        return brk;
    }
    brk = program->type == ET_DYN ? ELF_ET_DYN_BASE : brk + PAGE_SIZE;
    return mmapRandomizePage(brk, BRK_RANGE, word);
}

// setup_arg_pages' stack_expand: the stack grown at once by 128 KiB below what the exec put there.
static constexpr uint64_t STACK_EXPAND = 128 * 1024;

int execPickLayout(const struct ElfProgram *program, uint64_t stackLimit, bool randomize,
                   const uint64_t random[EXEC_RANDOM_WORDS], struct ExecLayout *layout) {
    uint64_t shift = mmapShift(randomize, random[EXEC_RANDOM_MMAP]);
    *layout = (struct ExecLayout){
        .mmapBase = mmapBase(stackLimit, randomize, shift),
        // mmap_legacy_base: __TASK_UNMAPPED_BASE, a third of user space, page-aligned, and the shift upward.
        .mmapLegacyBase = pageUp(TASK_SIZE / 3) + shift,
        .stackTop = stackTop(randomize, random[EXEC_RANDOM_STACK], random[EXEC_RANDOM_STACK_ALIGN]),
    };
    if (program->type == ET_DYN) {
        int error = dynamicBias(program, layout->mmapBase, &layout->bias);
        if (error != 0) {
            return error;
        }
    }
    layout->brk = breakStart(program, layout->bias, randomize, random[EXEC_RANDOM_BREAK]);
    return 0;
}

// A load's state: what it took, given back by finish whatever happened.
struct Load {
    const struct ExecContext *context;
    struct ElfProgram *program;
    uint8_t *stack;
    uint64_t stackSize;
    struct AddressSpace *space;
    // Where the vDSO's code went, 0 for nowhere.
    uint64_t vdso;
};

// The headers checked into load->program (lib/elf.h), against the whole of user space.
static int checkFile(struct Load *load, const uint8_t *file, uint64_t fileSize) {
    struct ElfHeader header = {};
    int error = elfCheckHeader(file, fileSize, &header);
    if (error != 0) {
        return error;
    }
    load->program = load->context->allocate(load->context->context, sizeof *load->program);
    if (load->program == nullptr) {
        return -ENOMEM;
    }
    return elfCheckSegments(&header, file + header.programHeadersAt, fileSize, USER_SPACE_END, load->program);
}

// create_elf_tables' input: the strings, and the vector's values with the bias added (AT_PHDR's too when no segment
// holds the table, as Linux adds it to 0).
static struct ElfStackInfo stackInfo(const struct Load *load, const struct ExecArguments *arguments,
                                     const struct ExecLayout *layout, const uint64_t random[EXEC_RANDOM_WORDS]) {
    const struct ExecContext *context = load->context;
    struct ElfStackInfo info = {
        .arguments = arguments->arguments,
        .argumentCount = arguments->argumentCount,
        .environment = arguments->environment,
        .environmentCount = arguments->environmentCount,
        .fileName = arguments->fileName,
        .entry = load->program->entry + layout->bias,
        .programHeaders = load->program->programHeaders + layout->bias,
        .programHeaderCount = load->program->programHeaderCount,
        .vdso = load->vdso,
        .hardwareCaps = context->hardwareCaps,
        .hardwareCaps2 = context->hardwareCaps2,
        .signalStackMin = context->signalStackMin,
        .uid = context->uid,
        .euid = context->uid,
        .gid = context->gid,
        .egid = context->gid,
        .shift = context->randomize ? random[EXEC_RANDOM_TABLES] % ELF_STACK_SHIFT_MAX : 0,
        .stackLimit = arguments->stackLimit,
    };
    memcpy(info.random, &random[EXEC_RANDOM_BYTES], sizeof info.random);
    return info;
}

// A buffer of elfStackMeasure's size, before any page is taken, so -E2BIG costs nothing.
static int measureStack(struct Load *load, const struct ElfStackInfo *info) {
    int error = elfStackMeasure(info, &load->stackSize);
    if (error != 0) {
        return error;
    }
    load->stack = load->context->allocate(load->context->context, load->stackSize);
    return load->stack == nullptr ? -ENOMEM : 0;
}

// create_elf_tables, last, as it tells where the rest went: built in the buffer, then copied to the pages mapStack
// mapped.
static int fillStack(struct Load *load, const struct ElfStackInfo *info, uint64_t stackTop, uint64_t *stackPointer) {
    int error = elfBuildStack(info, load->stack, load->stackSize, stackTop, stackPointer);
    if (error != 0) {
        return error;
    }
    uint64_t bufferStart = stackTop - load->stackSize;
    return addressSpaceCopyIn(load->space, *stackPointer, load->stack + (*stackPointer - bufferStart),
                              stackTop - *stackPointer);
}

// setup_arg_pages: the stack's region, 128 KiB more than the exec used, within the limit; growing down, as Linux's
// VM_STACK_FLAGS; executable only when PT_GNU_STACK asks. Made before the segments, so one over it is refused. Only
// the pages its bytes fill are mapped, as Linux's bprm pages; the rest come on first touch, and the stack grows past
// the region up to the limit (addressSpaceFault).
static int mapStack(struct Load *load, const struct ExecArguments *arguments, uint64_t stackTop) {
    uint64_t used = pageUp(load->stackSize);
    uint64_t size = used + STACK_EXPAND;
    uint64_t limit = pageDown(arguments->stackLimit);
    size = size > limit ? limit : size;
    size = size < used ? used : size;
    bool executable = load->program->executableStack;
    enum RegionFlags flags =
        REGION_READ | REGION_WRITE | REGION_GROWS_DOWN | REGION_ACCOUNT | (executable ? REGION_EXEC : 0);
    // get_arg_page's growth for the strings, then setup_arg_pages' for the room.
    if (!addressSpaceMayExpand(load->space, load->space->pageCounts, flags, used / PAGE_SIZE)) {
        return -E2BIG;
    }
    if (!addressSpaceMayExpand(load->space, load->space->pageCounts, flags, size / PAGE_SIZE)) {
        return -EFAULT;
    }
    int error = addressSpaceAddRegion(load->space, stackTop - size, size, flags);
    if (error != 0) {
        return error;
    }
    return addressSpaceMapZeroed(load->space, stackTop - used, used, PAGE_WRITE | (executable ? 0 : PAGE_NO_EXECUTE));
}

// elf_map and padzero: the pages around the segment's file part come from the file, as Linux maps whole file pages;
// past a file part followed by a bss they stay zero, and past the file's end too (Linux's SIGBUS there).
static int copySegment(struct AddressSpace *space, const struct ElfSegment *segment, uint64_t bias, const uint8_t *file,
                       uint64_t fileSize) {
    uint64_t address = segment->address + bias;
    uint64_t offset = address % PAGE_SIZE;
    uint64_t from = segment->fileOffset - offset;
    uint64_t size = offset + segment->fileSize;
    if (segment->memorySize == segment->fileSize) {
        size = pageUp(size) < fileSize - from ? pageUp(size) : fileSize - from;
    }
    return addressSpaceCopyIn(space, address - offset, file + from, size);
}

// elf_load: a segment's region with its rights, the pages holding its file bytes mapped and filled; the bss past them
// comes on first touch, as Linux's anonymous mapping for it. One with no rights is Linux's PROT_NONE mapping, a region
// that faults when touched, so no page is mapped; one of no size makes nothing, as elf_map.
static int mapSegment(struct AddressSpace *space, const struct ElfSegment *segment, uint64_t bias, const uint8_t *file,
                      uint64_t fileSize) {
    if (segment->memorySize == 0) {
        return 0;
    }
    uint64_t start = pageDown(segment->address + bias);
    uint64_t size = pageUp(segment->address + bias + segment->memorySize) - start;
    enum RegionFlags flags = ((segment->flags & PF_R) != 0 ? REGION_READ : 0) |
                             ((segment->flags & PF_W) != 0 ? REGION_WRITE | REGION_ACCOUNT : 0) |
                             ((segment->flags & PF_X) != 0 ? REGION_EXEC : 0);
    int error = addressSpaceAddRegion(space, start, size, flags);
    if (error != 0) {
        return error;
    }
    // Asked once it is added, as Linux's -EEXIST comes first; a refusal drops the whole space.
    if (!addressSpaceMayExpand(space, space->pageCounts, flags, 0)) {
        return -ENOMEM;
    }
    if (flags == 0 || segment->fileSize == 0) {
        return 0;
    }
    uint64_t rights =
        ((segment->flags & PF_W) != 0 ? PAGE_WRITE : 0) | ((segment->flags & PF_X) != 0 ? 0 : PAGE_NO_EXECUTE);
    uint64_t filled = pageUp(segment->address + bias + segment->fileSize) - start;
    error = addressSpaceMapZeroed(space, start, filled, rights);
    if (error != 0) {
        return error;
    }
    return copySegment(space, segment, bias, file, fileSize);
}

static int mapProgram(struct Load *load, const struct ExecLayout *layout, const uint8_t *file, uint64_t fileSize) {
    for (size_t index = 0; index < load->program->segmentCount; index++) {
        int error = mapSegment(load->space, &load->program->segments[index], layout->bias, file, fileSize);
        if (error != 0) {
            return error;
        }
    }
    return 0;
}

// Linux's map_vdso, once the program is mapped. Its pages are mapped at once, where Linux waits for the first touch:
// every libc reads them as it starts, and a fault costs more than an entry.
static int mapVdso(struct Load *load) {
    const struct ExecVdso *vdso = load->context->vdso;
    if (vdso == nullptr) {
        return 0;
    }
    uint64_t size = vdso->data.size + vdso->code.size;
    uint64_t start = 0;
    int error = mmapPickAddress(load->space, 0, size, 0, &start);
    if (error == 0) {
        error = addressSpaceAddSpecial(load->space, start, &vdso->data);
    }
    if (error == 0) {
        error = addressSpaceAddSpecial(load->space, start + vdso->data.size, &vdso->code);
    }
    if (error != 0) {
        return error;
    }
    mmapPopulate(load->space, start, size);
    load->vdso = start + vdso->data.size;
    return 0;
}

// load_elf_binary's start_data and end_data.
static void setData(struct AddressSpace *space, const struct ElfProgram *program, uint64_t bias) {
    for (size_t index = 0; index < program->segmentCount; index++) {
        uint64_t start = program->segments[index].address + bias;
        uint64_t end = start + program->segments[index].fileSize;
        space->startData = start > space->startData ? start : space->startData;
        space->endData = end > space->endData ? end : space->endData;
    }
}

static void setLayout(struct AddressSpace *space, const struct ExecLayout *layout, bool randomize) {
    space->mmapBase = layout->mmapBase;
    space->mmapLegacyBase = layout->mmapLegacyBase;
    space->randomize = randomize;
    space->startBrk = layout->brk;
    space->brk = layout->brk;
}

// Gives back the buffers, and on an error the space.
static int finish(struct Load *load, int error) {
    const struct ExecContext *context = load->context;
    if (load->stack != nullptr) {
        context->free(context->context, load->stack, load->stackSize);
    }
    if (load->program != nullptr) {
        context->free(context->context, load->program, sizeof *load->program);
    }
    if (error != 0 && load->space != nullptr) {
        addressSpacePut(load->space);
    }
    return error;
}

int execLoad(const struct ExecContext *context, const uint8_t *file, uint64_t fileSize,
             const struct ExecArguments *arguments, struct ExecImage *image) {
    struct Load load = {.context = context};
    *image = (struct ExecImage){};
    int error = checkFile(&load, file, fileSize);
    if (error != 0) {
        return finish(&load, error);
    }
    uint64_t random[EXEC_RANDOM_WORDS];
    context->random(context->context, random);
    struct ExecLayout layout = {};
    error = execPickLayout(load.program, arguments->stackLimit, context->randomize, random, &layout);
    if (error != 0) {
        return finish(&load, error);
    }
    struct ElfStackInfo info = stackInfo(&load, arguments, &layout, random);
    error = measureStack(&load, &info);
    if (error == 0) {
        error = addressSpaceCreate(context->memory, &load.space);
    }
    if (error != 0) {
        return finish(&load, error);
    }
    setLayout(load.space, &layout, context->randomize);
    setData(load.space, load.program, layout.bias);
    error = mapStack(&load, arguments, layout.stackTop);
    if (error == 0) {
        error = mapProgram(&load, &layout, file, fileSize);
    }
    if (error == 0) {
        error = mapVdso(&load);
    }
    uint64_t stackPointer = 0;
    if (error == 0) {
        info.vdso = load.vdso;
        error = fillStack(&load, &info, layout.stackTop, &stackPointer);
    }
    if (error != 0) {
        return finish(&load, error);
    }
    *image = (struct ExecImage){
        .space = load.space,
        .entry = info.entry,
        .stackPointer = stackPointer,
        .layout = layout,
    };
    return finish(&load, 0);
}
