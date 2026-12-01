#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/kernel_image.h"
#include "page_table_helpers.h"
#include "test.h"

static constexpr uint64_t BASE = 0xffffffff80000000;
// Not 2 MiB-aligned, as a loader may place the kernel: every page stays 4 KiB.
static constexpr uint64_t PHYSICAL = 0x7f00000 + PAGE_SIZE;

static struct FakePhysical fake;
static struct PageTableMemory memory;
static uint64_t root;

// Three pages of code, two of read-only data, four of data, the first read-only after init, a guard at the third.
static struct KernelImage image(void) {
    return (struct KernelImage){
        .virtualBase = BASE,
        .physicalBase = PHYSICAL,
        .textStart = BASE,
        .textEnd = BASE + 3 * PAGE_SIZE,
        .rodataStart = BASE + 3 * PAGE_SIZE,
        .rodataEnd = BASE + 5 * PAGE_SIZE,
        .dataStart = BASE + 5 * PAGE_SIZE,
        .roAfterInitEnd = BASE + 6 * PAGE_SIZE,
        .dataEnd = BASE + 9 * PAGE_SIZE,
        .guardPage = BASE + 7 * PAGE_SIZE,
    };
}

static int map(const struct KernelImage *kernel) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    return kernelImageMap(&memory, root, kernel);
}

// The bits that give a page its rights: writable, executable (no NX), user-reachable, global.
static uint64_t rights(uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, virtual, &translation), 0);
    CHECK_EQUAL(translation.physical, PHYSICAL + (virtual - BASE));
    return translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_USER | PAGE_GLOBAL);
}

TEST(eachSectionGetsItsOwnRights) {
    struct KernelImage kernel = image();
    REQUIRE_EQUAL(map(&kernel), 0);
    CHECK_EQUAL(rights(BASE), PAGE_GLOBAL);
    CHECK_EQUAL(rights(BASE + 2 * PAGE_SIZE), PAGE_GLOBAL);
    CHECK_EQUAL(rights(BASE + 3 * PAGE_SIZE), PAGE_GLOBAL | PAGE_NO_EXECUTE);
    CHECK_EQUAL(rights(BASE + 4 * PAGE_SIZE), PAGE_GLOBAL | PAGE_NO_EXECUTE);
    CHECK_EQUAL(rights(BASE + 5 * PAGE_SIZE), PAGE_GLOBAL | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(rights(BASE + 8 * PAGE_SIZE), PAGE_GLOBAL | PAGE_WRITE | PAGE_NO_EXECUTE);
}

// Walked page by page: no page of the image is both writable and executable.
TEST(noPageIsWritableAndExecutable) {
    struct KernelImage kernel = image();
    REQUIRE_EQUAL(map(&kernel), 0);
    for (uint64_t virtual = BASE; virtual < kernel.dataEnd; virtual += PAGE_SIZE) {
        struct PageTranslation translation = {};
        if (pageTableTranslate(&memory, root, virtual, &translation) == 0) {
            bool writable = (translation.flags & PAGE_WRITE) != 0;
            bool executable = (translation.flags & PAGE_NO_EXECUTE) == 0;
            CHECK(!(writable && executable));
        }
    }
}

TEST(theGuardPageIsLeftUnmapped) {
    struct KernelImage kernel = image();
    REQUIRE_EQUAL(map(&kernel), 0);
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&memory, root, kernel.guardPage, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&memory, root, kernel.dataEnd, &translation), -EFAULT);
    rights(kernel.guardPage - PAGE_SIZE);
    rights(kernel.guardPage + PAGE_SIZE);
}

TEST(withoutAGuardAllTheDataIsMapped) {
    struct KernelImage kernel = image();
    kernel.guardPage = 0;
    REQUIRE_EQUAL(map(&kernel), 0);
    CHECK_EQUAL(rights(BASE + 7 * PAGE_SIZE), PAGE_GLOBAL | PAGE_WRITE | PAGE_NO_EXECUTE);
}

// Code aligned to 2 MiB in both addresses takes 2 MiB pages; a kernel's code is never split across them.
TEST(alignedCodeTakesHugePages) {
    struct KernelImage kernel = {
        .virtualBase = BASE,
        .physicalBase = 0x8000000,
        .textStart = BASE,
        .textEnd = BASE + PAGE_SIZE_2M,
        .rodataStart = BASE + PAGE_SIZE_2M,
        .rodataEnd = BASE + PAGE_SIZE_2M,
        .dataStart = BASE + PAGE_SIZE_2M,
        .roAfterInitEnd = BASE + PAGE_SIZE_2M,
        .dataEnd = BASE + PAGE_SIZE_2M + PAGE_SIZE,
    };
    REQUIRE_EQUAL(map(&kernel), 0);
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, BASE + 5, &translation), 0);
    CHECK_EQUAL(translation.pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(translation.physical, 0x8000005u);
}

// The data read-only after init is mapped apart, so no huge page holds it and the rest: its rights can change alone
// (Linux's __ro_after_init, mark_rodata_ro).
TEST(theDataReadOnlyAfterInitIsMappedApart) {
    struct KernelImage kernel = {
        .virtualBase = BASE,
        .physicalBase = 0x8000000,
        .textStart = BASE,
        .textEnd = BASE + PAGE_SIZE_2M,
        .rodataStart = BASE + PAGE_SIZE_2M,
        .rodataEnd = BASE + PAGE_SIZE_2M,
        .dataStart = BASE + PAGE_SIZE_2M,
        .roAfterInitEnd = BASE + PAGE_SIZE_2M + PAGE_SIZE,
        .dataEnd = BASE + 3 * PAGE_SIZE_2M,
    };
    REQUIRE_EQUAL(map(&kernel), 0);
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, kernel.dataStart, &translation), 0);
    CHECK_EQUAL(translation.pageSize, PAGE_SIZE);
    CHECK((translation.flags & PAGE_WRITE) != 0);
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, BASE + 2 * PAGE_SIZE_2M, &translation), 0);
    CHECK_EQUAL(translation.pageSize, PAGE_SIZE_2M);
    CHECK_EQUAL(pageTableChange(&memory, root, kernel.dataStart, PAGE_SIZE, 0, PAGE_WRITE), 0);
}

TEST(aBadImageIsEinval) {
    struct KernelImage kernel = image();
    kernel.rodataEnd += 1;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.dataStart = kernel.rodataStart;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.guardPage = kernel.dataEnd;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.guardPage = kernel.rodataStart;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.roAfterInitEnd = kernel.dataStart - PAGE_SIZE;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.guardPage = kernel.dataStart;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.textStart = BASE - PAGE_SIZE;
    CHECK_EQUAL(map(&kernel), -EINVAL);
    kernel = image();
    kernel.physicalBase += 1;
    CHECK_EQUAL(map(&kernel), -EINVAL);
}
