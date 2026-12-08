#include "mm/layout.h"

#include "arch/paging.h"
#include "arch/sections.h"
#include "mm/page_array.h"

static constexpr uint64_t TIB = 1ull << 40;
static constexpr unsigned REGIONS = 3;

RO_AFTER_INIT struct KernelLayout kernelLayout = LAYOUT_FIXED;

static bool kaslrOff;

static const struct Setting LAYOUT_SETTINGS[] = {
    {.name = "nokaslr", .type = SETTING_BOOL, .variable = &kaslrOff},
};
const struct SettingsTable layoutSettings = SETTINGS_TABLE(LAYOUT_SETTINGS);

bool layoutKaslrOff(void) {
    return kaslrOff;
}

static uint64_t roundUpToTib(uint64_t bytes) {
    return (bytes + TIB - 1) / TIB * TIB;
}

uint64_t layoutSafeReturn(uint64_t imageStart, uint64_t imageEnd, LayoutPick *pick, void *context) {
    static constexpr uint32_t PLACES = (uint32_t)(-KERNEL_VIRTUAL_BASE / PAGE_SIZE_2M) - 1;
    uint32_t first = (uint32_t)((imageStart - KERNEL_VIRTUAL_BASE) / PAGE_SIZE_2M);
    uint32_t end = (uint32_t)((imageEnd - 1 - KERNEL_VIRTUAL_BASE) / PAGE_SIZE_2M) + 1;
    end = end > PLACES ? PLACES : end;
    uint32_t place = pick(context, PLACES - (end - first));
    return KERNEL_VIRTUAL_BASE + (place < first ? place : place + end - first) * PAGE_SIZE_2M;
}

void layoutRandomize(struct KernelLayout *layout, uint64_t ramTop, LayoutPick *pick, void *context) {
    uint64_t directMapSize = roundUpToTib(ramTop == 0 ? 1 : ramTop);
    directMapSize = directMapSize > DIRECT_MAP_SIZE ? DIRECT_MAP_SIZE : directMapSize;
    uint64_t pageArraySize = roundUpToTib(directMapSize / PAGE_SIZE * sizeof(struct Page));
    const uint64_t sizes[REGIONS] = {directMapSize, VMALLOC_SIZE, pageArraySize};
    uint64_t room = LAYOUT_SPACE_END - LAYOUT_SPACE_START - (REGIONS - 1) * LAYOUT_STEP;
    for (unsigned region = 0; region < REGIONS; region++) {
        room -= sizes[region];
    }
    layout->room = room;
    uint64_t starts[REGIONS];
    uint64_t at = LAYOUT_SPACE_START;
    for (unsigned region = 0; region < REGIONS; region++) {
        uint64_t share = room / (REGIONS - region);
        uint64_t moved = pick(context, (uint32_t)(share / LAYOUT_STEP + 1)) * LAYOUT_STEP;
        at += moved;
        starts[region] = at;
        at += sizes[region] + LAYOUT_STEP;
        room -= moved;
    }
    layout->directMapStart = starts[0];
    layout->directMapSize = directMapSize;
    layout->vmallocStart = starts[1];
    layout->pageArrayStart = starts[2];
    layout->pageArraySize = pageArraySize;
}
