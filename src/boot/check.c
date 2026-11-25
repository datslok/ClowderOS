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

int bootCheck(struct BootInfo *info) {
    int error = bootCheckMemoryMap(info);
    if (error != 0) {
        return error;
    }
    error = bootCheckKernel(info);
    if (error != 0) {
        return error;
    }
    return bootCheckDirectMap(info);
}
