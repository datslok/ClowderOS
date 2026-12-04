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

// Limine's KASLR slides it anywhere in the top 2 GiB, a page at a time (docs/research/KASLR.md).
TEST(aSlidKernelPasses) {
    struct BootInfo *handOver = validHandOver();
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE + 0x2a5f3000;
    CHECK_EQUAL(bootCheckKernel(handOver), 0);
    handOver->kernelVirtualBase = 0xffffffffffe00000;
    CHECK_EQUAL(bootCheckKernel(handOver), 0);
}

// Below the top 2 GiB, the protocol's floor and our page tables' room for the image; off a page, unmappable.
TEST(aKernelBelowTheTopOrOffAPageFails) {
    struct BootInfo *handOver = validHandOver();
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE - 0x1000;
    CHECK_EQUAL(bootCheckKernel(handOver), -EFAULT);
    handOver->kernelVirtualBase = 0xffff800000000000;
    CHECK_EQUAL(bootCheckKernel(handOver), -EFAULT);
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE + 0x200800;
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

// QEMU's screen: 1280x800, 32 bits a pixel, red, green and blue at bits 16, 8 and 0.
static struct BootInfo *validScreen(void) {
    info.hasFramebuffer = true;
    info.framebuffer = (struct BootFramebuffer){
        .address = (void *)0xffff8000fd000000,
        .width = 1280,
        .height = 800,
        .pitch = 5120,
        .bitsPerPixel = 32,
        .pixels = BOOT_PIXELS_RGB,
        .redSize = 8,
        .redShift = 16,
        .greenSize = 8,
        .greenShift = 8,
        .blueSize = 8,
        .blueShift = 0,
    };
    return &info;
}

TEST(aValidScreenIsKept) {
    struct BootInfo *screen = validScreen();
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, true);
    // Rows padded past the picture, as firmware does for alignment.
    screen = validScreen();
    screen->framebuffer.pitch = 5376;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, true);
}

// Each way a screen cannot be drawn on: the kernel runs on without one, as Managarm does.
TEST(aScreenWeCannotDrawOnIsDropped) {
    struct BootInfo *screen = validScreen();
    screen->framebuffer.address = nullptr;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.pixels = BOOT_PIXELS_OTHER;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.bitsPerPixel = 24;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.width = 0;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.height = 0;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
}

// A row must hold the picture's width: 4 bytes a pixel.
TEST(rowsNarrowerThanThePictureAreDropped) {
    struct BootInfo *screen = validScreen();
    screen->framebuffer.pitch = 5116;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
}

// Every pixel on a 4-byte boundary, so the console writes whole pixels at aligned addresses; UEFI's pitch is pixels
// per line times 4 and its framebuffer starts on a page, so a real screen always passes.
TEST(pixelsOffTheirBoundaryAreDropped) {
    struct BootInfo *screen = validScreen();
    screen->framebuffer.pitch = 5122;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.address = (void *)0xffff8000fd000002;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
}

// The size is pitch * height, not width * height * 4 (Asterinas's slip), and no product or end may wrap.
TEST(aScreenWhoseSizeWrapsIsDropped) {
    struct BootInfo *screen = validScreen();
    screen->framebuffer.width = 1ull << 62;
    screen->framebuffer.pitch = 5120;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    // 5120 * 2^54 is 5 * 2^64: wrapped, the size would be 0 and fit anywhere.
    screen = validScreen();
    screen->framebuffer.height = 1ull << 54;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.address = (void *)(UINT64_MAX - 3 - 5120 * 799);
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.address = (void *)(UINT64_MAX - 3 - 5120 * 800);
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, true);
    // Padded rows there: it fits only when sized by width, which it is not.
    screen = validScreen();
    screen->framebuffer.address = (void *)(UINT64_MAX - 3 - 5120 * 800);
    screen->framebuffer.pitch = 5376;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
}

// The console builds a pixel from these: each colour at most 8 bits, inside the 32.
TEST(aColourOutsideThePixelIsDropped) {
    struct BootInfo *screen = validScreen();
    screen->framebuffer.redShift = 28;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.greenSize = 9;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.blueSize = 0;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, false);
    screen = validScreen();
    screen->framebuffer.redShift = 24;
    bootCheckFramebuffer(screen);
    CHECK_EQUAL(screen->hasFramebuffer, true);
}

// A bad screen is no reason to stop: bootCheck drops it and passes.
TEST(bootCheckDropsABadScreenAndPasses) {
    struct BootInfo *handOver = validHandOver();
    validScreen()->framebuffer.bitsPerPixel = 16;
    CHECK_EQUAL(bootCheck(handOver), 0);
    CHECK_EQUAL(handOver->hasFramebuffer, false);
}

// Each failed check says why in plain words, for the log; the tests above show when each fails.
static const char *memoryMapRefusal(struct BootInfo *map) {
    map->refusal = nullptr;
    bootCheckMemoryMap(map);
    return map->refusal;
}

TEST(eachMemoryMapRefusalSaysWhy) {
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x2000, 0x1000, USABLE}, {0x1000, 0x1000, RESERVED})),
                "memory map not sorted");
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x1000, 0x1000, USABLE}, {0xfffffffffffff000, 0x1000, RESERVED})),
                "a memory map entry wraps past the top of memory");
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x1000, 0x2000, USABLE}, {0x2000, 0x10, RESERVED})),
                "a memory map entry overlaps usable memory before it");
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x1800, 0x1000, USABLE})), "usable memory not in whole pages");
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x0, 0x3000, RESERVED}, {0x2000, 0x1000, USABLE})),
                "usable memory overlaps a memory map entry before it");
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x1000, 0x1000, RESERVED})), "no usable memory");
    CHECK_EQUAL(memoryMapRefusal(MAP_OF({0x1000, 0x1000, USABLE})), (const char *)nullptr);
}

TEST(eachKernelAndDirectMapRefusalSaysWhy) {
    struct BootInfo *handOver = validHandOver();
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE - 0x1000;
    bootCheckKernel(handOver);
    CHECK_EQUAL(handOver->refusal, "the kernel is below the top 2 GiB");
    handOver = validHandOver();
    handOver->kernelVirtualBase = KERNEL_VIRTUAL_BASE + 0x800;
    bootCheckKernel(handOver);
    CHECK_EQUAL(handOver->refusal, "the kernel's virtual address is not on a page");
    handOver = validHandOver();
    handOver->kernelPhysicalBase = 0x200800;
    bootCheckKernel(handOver);
    CHECK_EQUAL(handOver->refusal, "the kernel's physical address is not on a page");
    handOver = validHandOver();
    handOver->kernelPhysicalBase = 0x300000;
    bootCheckKernel(handOver);
    CHECK_EQUAL(handOver->refusal, "the kernel is not in a kernel memory region");
    handOver = validHandOver();
    handOver->directMapOffset = 0x00007fffff000000;
    bootCheckDirectMap(handOver);
    CHECK_EQUAL(handOver->refusal, "the direct map is not in the top half");
    handOver = validHandOver();
    handOver->directMapOffset = 0xffff800000000800;
    bootCheckDirectMap(handOver);
    CHECK_EQUAL(handOver->refusal, "the direct map's offset is not on a page");
}

static const char *screenRefusalAfterCheck(struct BootInfo *screen) {
    screen->screenRefusal = nullptr;
    bootCheckFramebuffer(screen);
    return screen->screenRefusal;
}

TEST(eachScreenRefusalSaysWhy) {
    struct BootInfo *screen = validScreen();
    screen->framebuffer.address = nullptr;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "no address");
    screen = validScreen();
    screen->framebuffer.bitsPerPixel = 24;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "pixels not RGB at 32 bits");
    screen = validScreen();
    screen->framebuffer.pixels = BOOT_PIXELS_OTHER;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "pixels not RGB at 32 bits");
    screen = validScreen();
    screen->framebuffer.height = 0;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "no width or height");
    screen = validScreen();
    screen->framebuffer.blueShift = 30;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "a colour outside its pixel");
    screen = validScreen();
    screen->framebuffer.pitch = 5116;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "rows narrower than the picture");
    screen = validScreen();
    screen->framebuffer.pitch = 5122;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "pixels not on 4-byte boundaries");
    screen = validScreen();
    screen->framebuffer.height = 1ull << 54;
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "its size wraps past the top of memory");
    screen = validScreen();
    screen->framebuffer.address = (void *)(UINT64_MAX - 3 - 5120 * 799);
    CHECK_EQUAL(screenRefusalAfterCheck(screen), "its size wraps past the top of memory");
    CHECK_EQUAL(screenRefusalAfterCheck(validScreen()), (const char *)nullptr);
}
