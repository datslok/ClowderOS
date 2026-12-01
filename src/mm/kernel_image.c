#include "mm/kernel_image.h"

#include "arch/paging.h"
#include "lib/errno.h"

#include <stddef.h>

static constexpr uint64_t TEXT_FLAGS = PAGE_GLOBAL;
static constexpr uint64_t RODATA_FLAGS = PAGE_GLOBAL | PAGE_NO_EXECUTE;
static constexpr uint64_t DATA_FLAGS = PAGE_GLOBAL | PAGE_WRITE | PAGE_NO_EXECUTE;

static bool imageIsValid(const struct KernelImage *image) {
    uint64_t bounds[] = {image->textStart, image->textEnd,        image->rodataStart, image->rodataEnd,
                         image->dataStart, image->roAfterInitEnd, image->dataEnd};
    uint64_t previous = image->virtualBase;
    for (size_t index = 0; index < sizeof(bounds) / sizeof(bounds[0]); index++) {
        if (bounds[index] % PAGE_SIZE != 0 || bounds[index] < previous) {
            return false;
        }
        previous = bounds[index];
    }
    if (image->virtualBase % PAGE_SIZE != 0 || image->physicalBase % PAGE_SIZE != 0) {
        return false;
    }
    uint64_t guard = image->guardPage;
    return guard == 0 || (guard % PAGE_SIZE == 0 && guard >= image->roAfterInitEnd && guard < image->dataEnd);
}

// Maps [start, end) of the image, nothing when empty.
static int mapSection(const struct PageTableMemory *memory, uint64_t root, const struct KernelImage *image,
                      uint64_t start, uint64_t end, uint64_t flags) {
    if (end == start) {
        return 0;
    }
    uint64_t physical = image->physicalBase + (start - image->virtualBase);
    return pageTableMap(memory, root, start, physical, end - start, flags, PAGE_SIZE_2M);
}

int kernelImageMap(const struct PageTableMemory *memory, uint64_t root, const struct KernelImage *image) {
    if (!imageIsValid(image)) {
        return -EINVAL;
    }
    // The data read-only after init first, apart; the rest in two pieces around the guard, without one the first
    // piece empty.
    uint64_t rest = image->roAfterInitEnd;
    uint64_t guardStart = image->guardPage == 0 ? rest : image->guardPage;
    uint64_t guardEnd = image->guardPage == 0 ? rest : image->guardPage + PAGE_SIZE;
    const struct {
        uint64_t start;
        uint64_t end;
        uint64_t flags;
    } sections[] = {
        {.start = image->textStart, .end = image->textEnd, .flags = TEXT_FLAGS},
        {.start = image->rodataStart, .end = image->rodataEnd, .flags = RODATA_FLAGS},
        {.start = image->dataStart, .end = rest, .flags = DATA_FLAGS},
        {.start = rest, .end = guardStart, .flags = DATA_FLAGS},
        {.start = guardEnd, .end = image->dataEnd, .flags = DATA_FLAGS},
    };
    for (size_t index = 0; index < sizeof(sections) / sizeof(sections[0]); index++) {
        int error = mapSection(memory, root, image, sections[index].start, sections[index].end, sections[index].flags);
        if (error != 0) {
            return error;
        }
    }
    return 0;
}
