#include "mm/entry_area.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/layout.h"

static_assert(LAYOUT_SPACE_END == ENTRY_AREA_START);

static constexpr uint64_t READ_ONLY = PAGE_NO_EXECUTE;
static constexpr uint64_t READ_WRITE = PAGE_WRITE | PAGE_NO_EXECUTE;

// The slot's first page is the IDT's.
static constexpr uint64_t CORE_AREAS_START = ENTRY_AREA_START + PAGE_SIZE;
static constexpr uint64_t CORE_AREA_SIZE = ENTRY_AREA_CORE_PAGES * PAGE_SIZE;
static constexpr uint32_t CORE_AREAS_MOST = (ENTRY_AREA_SIZE - PAGE_SIZE) / CORE_AREA_SIZE;

static struct EntryAreas *kernelAreas;

void entryAreasUse(struct EntryAreas *areas) {
    kernelAreas = areas;
}

struct EntryAreas *entryAreasKernel(void) {
    return kernelAreas;
}

int entryAreasStart(struct EntryAreas *areas) {
    int error = pageTablePrepareTop(areas->tables, areas->kernelRoot, ENTRY_AREA_START, ENTRY_AREA_SIZE);
    if (error != 0) {
        return error;
    }
    error = pageTableCreate(areas->tables, &areas->userRoot);
    if (error != 0) {
        return error;
    }
    pageTableShareTop(areas->tables, areas->kernelRoot, areas->userRoot, ENTRY_AREA_START);
    return 0;
}

// The pages the kernel's table maps at [from, from + size), each wherever it lies, mapped at to in root too.
static int mapAgain(const struct EntryAreas *areas, uint64_t root, uint64_t to, uintptr_t from, uint64_t size,
                    uint64_t flags) {
    for (uint64_t offset = 0; offset < size; offset += PAGE_SIZE) {
        struct PageTranslation page = {};
        int error = pageTableTranslate(areas->tables, areas->kernelRoot, from + offset, &page);
        if (error == 0) {
            error = pageTableMap(areas->tables, root, to + offset, page.physical, PAGE_SIZE, flags, PAGE_SIZE);
        }
        if (error != 0) {
            return error;
        }
    }
    return 0;
}

int entryAreasShare(const struct EntryAreas *areas, uintptr_t virtual, uint64_t size, uint64_t flags) {
    return mapAgain(areas, areas->userRoot, virtual, virtual, size, flags);
}

int entryAreasAddIdt(const struct EntryAreas *areas, uintptr_t idt) {
    return mapAgain(areas, areas->kernelRoot, ENTRY_AREA_START, idt, PAGE_SIZE, READ_ONLY);
}

static int mapCore(const struct EntryAreas *areas, const struct EntryAreaCore *core, uint64_t start) {
    uint64_t root = areas->kernelRoot;
    int error =
        mapAgain(areas, root, start + ENTRY_AREA_STACK_PAGE * PAGE_SIZE, core->entryStack, PAGE_SIZE, READ_WRITE);
    if (error == 0) {
        error = mapAgain(areas, root, start + ENTRY_AREA_TABLES_PAGE * PAGE_SIZE, core->tables, PAGE_SIZE, READ_ONLY);
    }
    for (size_t index = 0; index < ENTRY_AREA_IST_STACKS && error == 0; index++) {
        uint64_t page = ENTRY_AREA_IST_PAGE + index * ENTRY_AREA_IST_STRIDE;
        error = mapAgain(areas, root, start + page * PAGE_SIZE, core->istStacks[index],
                         ENTRY_AREA_IST_PAGES * PAGE_SIZE, READ_WRITE);
    }
    // Last, so a failure before it leaves nothing outside the area. Writable: the syscall entry's scratch word.
    return error != 0 ? error : entryAreasShare(areas, core->tables, PAGE_SIZE, READ_WRITE);
}

int entryAreasAddCore(struct EntryAreas *areas, const struct EntryAreaCore *core, uint64_t *start) {
    if (core->number >= areas->cores || areas->cores > CORE_AREAS_MOST) {
        return -EINVAL;
    }
    // Each core draws within a share of its own, so no two areas meet.
    uint64_t place = core->number;
    if (areas->pick != nullptr) {
        uint32_t share = CORE_AREAS_MOST / areas->cores;
        place = place * share + areas->pick(areas->context, share);
    }
    *start = CORE_AREAS_START + place * CORE_AREA_SIZE;
    int error = mapCore(areas, core, *start);
    if (error != 0) {
        // No TLB holds them: nothing has used the area yet.
        pageTableUnmap(areas->tables, areas->kernelRoot, *start, CORE_AREA_SIZE);
        return error;
    }
    areas->added++;
    return 0;
}
