// Checks of the hand-over (boot/check.h): one pass over the memory map, so the cost grows with its entries, 100-200
// on a UEFI PC; nothing after boot.
#include "boot/check.h"

#include "arch/page.h"
#include "lib/errno.h"

// The memory the kernel will hand out: Limine promises it whole pages, overlapping no other entry.
static bool isGuarded(enum BootMemoryType type) {
    return type == BOOT_MEMORY_USABLE || type == BOOT_MEMORY_LOADER_RECLAIMABLE;
}

// As Linux and FreeBSD skip them: an empty entry says nothing.
static void dropEmptyRegions(struct BootInfo *info) {
    size_t kept = 0;
    for (size_t index = 0; index < info->memoryRegionCount; index++) {
        if (info->memoryRegions[index].length != 0) {
            info->memoryRegions[kept] = info->memoryRegions[index];
            kept++;
        }
    }
    info->memoryRegionCount = kept;
}

// In a sorted map, a region overlaps an earlier one exactly when it starts before the furthest end so far; guarded
// regions never overlap each other, so the last one's end is theirs.
static int checkMemoryMap(const struct BootInfo *info) {
    uint64_t previousBase = 0;
    uint64_t furthestEnd = 0;
    uint64_t guardedEnd = 0;
    bool hasUsable = false;
    for (size_t index = 0; index < info->memoryRegionCount; index++) {
        const struct BootMemoryRegion *region = &info->memoryRegions[index];
        if (region->base < previousBase || region->length > UINT64_MAX - region->base) {
            return -EINVAL;
        }
        uint64_t end = region->base + region->length;
        if (region->base < guardedEnd) {
            return -EINVAL;
        }
        if (isGuarded(region->type)) {
            if (region->base % PAGE_SIZE != 0 || region->length % PAGE_SIZE != 0 || region->base < furthestEnd) {
                return -EINVAL;
            }
            guardedEnd = end;
        }
        hasUsable = hasUsable || region->type == BOOT_MEMORY_USABLE;
        previousBase = region->base;
        furthestEnd = end > furthestEnd ? end : furthestEnd;
    }
    return hasUsable ? 0 : -ENOMEM;
}

int bootCheckMemoryMap(struct BootInfo *info) {
    dropEmptyRegions(info);
    return checkMemoryMap(info);
}

// The kernel is not relocatable, so it must be where it was linked; and its pages must be in a kernel region, or
// they could be handed out as free memory.
int bootCheckKernel(const struct BootInfo *info) {
    uint64_t base = info->kernelPhysicalBase;
    if (info->kernelVirtualBase != KERNEL_VIRTUAL_BASE || base % PAGE_SIZE != 0) {
        return -EFAULT;
    }
    for (size_t index = 0; index < info->memoryRegionCount; index++) {
        const struct BootMemoryRegion *region = &info->memoryRegions[index];
        if (region->type == BOOT_MEMORY_KERNEL_AND_MODULES && base >= region->base &&
            base - region->base < region->length) {
            return 0;
        }
    }
    return -EFAULT;
}

int bootCheckDirectMap(const struct BootInfo *info) {
    if (info->directMapOffset < TOP_HALF_START || info->directMapOffset % PAGE_SIZE != 0) {
        return -EFAULT;
    }
    return 0;
}

// The pixels the console draws: 32 bits, so 4 bytes.
static constexpr uint16_t BITS_PER_PIXEL = 32;
static constexpr uint64_t BYTES_PER_PIXEL = BITS_PER_PIXEL / 8;
static constexpr uint8_t MOST_BITS_PER_COLOUR = 8;

// A colour the console can place: 1 to 8 bits, inside the pixel.
static bool colourFits(uint8_t size, uint8_t shift) {
    return size >= 1 && size <= MOST_BITS_PER_COLOUR && shift <= BITS_PER_PIXEL - size;
}

// Every product and end checked before it is computed, so none wraps.
static bool canDrawOn(const struct BootFramebuffer *screen) {
    uint64_t address = (uint64_t)(uintptr_t)screen->address;
    if (screen->address == nullptr || screen->pixels != BOOT_PIXELS_RGB || screen->bitsPerPixel != BITS_PER_PIXEL ||
        screen->width == 0 || screen->height == 0) {
        return false;
    }
    if (!colourFits(screen->redSize, screen->redShift) || !colourFits(screen->greenSize, screen->greenShift) ||
        !colourFits(screen->blueSize, screen->blueShift)) {
        return false;
    }
    if (screen->width > UINT64_MAX / BYTES_PER_PIXEL || screen->pitch < screen->width * BYTES_PER_PIXEL) {
        return false;
    }
    if (screen->height > UINT64_MAX / screen->pitch) {
        return false;
    }
    return screen->pitch * screen->height <= UINT64_MAX - address;
}

void bootCheckFramebuffer(struct BootInfo *info) {
    info->hasFramebuffer = info->hasFramebuffer && canDrawOn(&info->framebuffer);
}

int bootCheck(struct BootInfo *info) {
    int error = bootCheckMemoryMap(info);
    if (error != 0) {
        return error;
    }
    error = bootCheckKernel(info);
    if (error != 0) {
        return error;
    }
    error = bootCheckDirectMap(info);
    if (error != 0) {
        return error;
    }
    bootCheckFramebuffer(info);
    return 0;
}
