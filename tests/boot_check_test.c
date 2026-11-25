#include "boot/check.h"
#include "lib/errno.h"
#include "test.h"

static struct BootInfo info;

// A memory map of these regions, in this order.
static struct BootInfo *mapOf(const struct BootMemoryRegion *regions, size_t count) {
    for (size_t index = 0; index < count; index++) {
        info.memoryRegions[index] = regions[index];
    }
    info.memoryRegionCount = count;
    return &info;
}

#define MAP_OF(...)                                                                                                    \
    mapOf((const struct BootMemoryRegion[]){__VA_ARGS__},                                                              \
          sizeof((const struct BootMemoryRegion[]){__VA_ARGS__}) / sizeof(struct BootMemoryRegion))

static constexpr enum BootMemoryType USABLE = BOOT_MEMORY_USABLE;
static constexpr enum BootMemoryType RESERVED = BOOT_MEMORY_RESERVED;
static constexpr enum BootMemoryType RECLAIMABLE = BOOT_MEMORY_LOADER_RECLAIMABLE;

// As QEMU's firmware and Limine hand it over, shortened.
TEST(aRealMapPasses) {
    struct BootInfo *map = MAP_OF({0x0, 0xa0000, USABLE}, {0xa0000, 0x60000, RESERVED}, {0x100000, 0x6f00000, USABLE},
                                  {0x7000000, 0x123, BOOT_MEMORY_ACPI_NVS}, {0x7001000, 0x5000, RECLAIMABLE},
                                  {0xfd000000, 0x3e8000, BOOT_MEMORY_FRAMEBUFFER});
    CHECK_EQUAL(bootCheckMemoryMap(map), 0);
    CHECK_EQUAL(map->memoryRegionCount, 6u);
}

// As Linux and FreeBSD skip them: an empty entry says nothing, so even an unaligned one does not fail.
TEST(emptyEntriesAreDropped) {
    struct BootInfo *map =
        MAP_OF({0x1000, 0, RESERVED}, {0x1000, 0x1000, USABLE}, {0x2001, 0, USABLE}, {0x3000, 0x2000, RESERVED});
    REQUIRE_EQUAL(bootCheckMemoryMap(map), 0);
    REQUIRE_EQUAL(map->memoryRegionCount, 2u);
    CHECK_EQUAL(map->memoryRegions[0].base, 0x1000u);
    CHECK_EQUAL(map->memoryRegions[0].type, USABLE);
    CHECK_EQUAL(map->memoryRegions[1].base, 0x3000u);
    CHECK_EQUAL(map->memoryRegions[1].type, RESERVED);
}

// As Linux refuses a map whose base + size wraps past the top of the address space.
TEST(anEntryPastTheTopFails) {
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0xfffffffffffff000, 0x1000, RESERVED})), -EINVAL);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0xfffffffffffff000, 0xfff, RESERVED})), 0);
}

// Limine promises the map sorted by base; entries of other types may share one.
TEST(anUnsortedMapFails) {
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x2000, 0x1000, USABLE}, {0x1000, 0x1000, RESERVED})), -EINVAL);
    // Out of order with no overlap: only the order is wrong.
    CHECK_EQUAL(
        bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0x5000, 0x10, RESERVED}, {0x3000, 0x10, RESERVED})),
        -EINVAL);
    CHECK_EQUAL(
        bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0x3000, 0x10, RESERVED}, {0x3000, 0x20, RESERVED})), 0);
}

// Limine promises usable and loader-reclaimable entries whole pages; other types need not be.
TEST(aUsableEntryNotWholePagesFails) {
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1800, 0x1000, USABLE})), -EINVAL);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1800, USABLE})), -EINVAL);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0x3000, 0x800, RECLAIMABLE})), -EINVAL);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0x3000, 0x800, RESERVED})), 0);
}

// Limine promises usable and loader-reclaimable entries overlap no other entry, before or after them.
TEST(anOverlapWithUsableMemoryFails) {
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x0, 0x3000, RESERVED}, {0x2000, 0x1000, USABLE})), -EINVAL);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x2000, USABLE}, {0x2000, 0x10, RESERVED})), -EINVAL);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0x1000, 0x2000, RECLAIMABLE})), -EINVAL);
    // A long reserved entry reaching past a short one still counts.
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x0, 0x8000, RESERVED}, {0x1000, 0x10, RESERVED}, {0x4000, 0x1000, USABLE})),
                -EINVAL);
}

TEST(touchingAndOtherOverlapsPass) {
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x0, 0x1000, RESERVED}, {0x1000, 0x1000, USABLE},
                                          {0x2000, 0x1000, RECLAIMABLE}, {0x3000, 0x10, RESERVED})),
                0);
    CHECK_EQUAL(
        bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, USABLE}, {0x4000, 0x3000, RESERVED}, {0x5000, 0x10, RESERVED})), 0);
}

// No usable memory, empty entries aside, and the kernel has nowhere to put anything.
TEST(noUsableMemoryFails) {
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0x1000, RESERVED}, {0x2000, 0x1000, RECLAIMABLE})), -ENOMEM);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0, USABLE}, {0x2000, 0x1000, RESERVED})), -ENOMEM);
    CHECK_EQUAL(bootCheckMemoryMap(MAP_OF({0x1000, 0, USABLE})), -ENOMEM);
}

// A hand-over that passes every check: a kernel region at 2 MiB holding the kernel, linked where Limine put it.
static struct BootInfo *validHandOver(void) {
    struct BootInfo *handOver = MAP_OF({0x1000, 0x9f000, USABLE}, {0x200000, 0x5000, BOOT_MEMORY_KERNEL_AND_MODULES},
                                       {0x300000, 0x1000000, USABLE});
    handOver->kernelPhysicalBase = 0x200000;
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE;
    handOver->directMapOffset = 0xffff800000000000;
    return handOver;
}

TEST(aValidKernelAndDirectMapPass) {
    CHECK_EQUAL(bootCheckKernel(validHandOver()), 0);
    CHECK_EQUAL(bootCheckDirectMap(validHandOver()), 0);
    CHECK_EQUAL(bootCheck(validHandOver()), 0);
}

// It is not relocatable: its code holds the addresses it was linked at (src/arch/kernel.ld).
TEST(aKernelOffItsLinkAddressFails) {
    struct BootInfo *handOver = validHandOver();
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE + 0x200000;
    CHECK_EQUAL(bootCheckKernel(handOver), -EFAULT);
}

TEST(aKernelNotOnAPageFails) {
    struct BootInfo *handOver = validHandOver();
    handOver->kernelPhysicalBase = 0x200800;
    CHECK_EQUAL(bootCheckKernel(handOver), -EFAULT);
}

// Anywhere else, the kernel's own pages could be handed out as free memory.
TEST(aKernelOutsideItsRegionFails) {
    struct BootInfo *handOver = validHandOver();
    handOver->kernelPhysicalBase = 0x300000;
    CHECK_EQUAL(bootCheckKernel(handOver), -EFAULT);
    handOver->kernelPhysicalBase = 0x205000;
    CHECK_EQUAL(bootCheckKernel(handOver), -EFAULT);
    handOver->kernelPhysicalBase = 0x204000;
    CHECK_EQUAL(bootCheckKernel(handOver), 0);
}

// The direct map lives in the top half, where Limine's pointers point; 4-level paging's top half starts at
// 0xffff800000000000.
TEST(aDirectMapOutsideTheTopHalfFails) {
    struct BootInfo *handOver = validHandOver();
    handOver->directMapOffset = 0x00007fffff000000;
    CHECK_EQUAL(bootCheckDirectMap(handOver), -EFAULT);
    handOver->directMapOffset = 0xffff7ffffffff000;
    CHECK_EQUAL(bootCheckDirectMap(handOver), -EFAULT);
}

TEST(aDirectMapNotOnAPageFails) {
    struct BootInfo *handOver = validHandOver();
    handOver->directMapOffset = 0xffff800000000800;
    CHECK_EQUAL(bootCheckDirectMap(handOver), -EFAULT);
}

// bootCheck runs every check, the memory map's first.
TEST(bootCheckRunsEveryCheck) {
    struct BootInfo *handOver = validHandOver();
    handOver->memoryRegions[0].base = 0x1800;
    CHECK_EQUAL(bootCheck(handOver), -EINVAL);
    handOver = validHandOver();
    handOver->kernelPhysicalBase = 0x300000;
    CHECK_EQUAL(bootCheck(handOver), -EFAULT);
    handOver = validHandOver();
    handOver->directMapOffset = 0;
    CHECK_EQUAL(bootCheck(handOver), -EFAULT);
}
