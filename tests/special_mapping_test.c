// The kernel's own pages in a space (mm/address_space.h's SpecialMapping, the vDSO's), against Linux's
// _install_special_mapping, special_mapping_split and the checks on VM_DONTEXPAND in mprotect, madvise and mremap: two
// pages of "code" at HERE, which may be made writable, and one of "data" right below, which may only be read.
#include "lib/errno.h"
#include "mm/madvise.h"
#include "mm/mmap.h"
#include "mm/mprotect.h"
#include "mm/mremap.h"
#include "region_pages_helpers.h"

static constexpr uint64_t DATA = HERE - PAGE_SIZE;
static constexpr uint64_t AWAY = 0x20000000;
static constexpr size_t IMAGE_PAGES = 3;
static constexpr enum RegionFlags CODE_FLAGS = REGION_READ | REGION_EXEC | REGION_DONT_EXPAND;

static struct SpecialMapping data;
static struct SpecialMapping code;

static unsigned char *imageByte(uint64_t physical) {
    return fakeSpaces.tables.reach(fakeSpaces.tables.context, physical);
}

// The image's three pages, one after another, their first bytes 0xd0, 0xc0 and 0xc1.
static struct AddressSpace *spaceWithSpecials(void) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    uint64_t image[IMAGE_PAGES];
    static const unsigned char MARKS[IMAGE_PAGES] = {0xd0, 0xc0, 0xc1};
    for (size_t index = 0; index < IMAGE_PAGES; index++) {
        REQUIRE_EQUAL(fakeSpaces.tables.allocate(fakeSpaces.tables.context, &image[index]), 0);
        REQUIRE_EQUAL(image[index], image[0] + index * PAGE_SIZE);
        *imageByte(image[index]) = MARKS[index];
    }
    fakeSpaces.memory.kernelImage = (struct PhysicalRange){.base = image[0], .size = IMAGE_PAGES * PAGE_SIZE};
    data = (struct SpecialMapping){
        .physical = image[0], .size = PAGE_SIZE, .flags = REGION_READ | REGION_DONT_DUMP, .mayHave = REGION_READ};
    code = (struct SpecialMapping){
        .physical = image[1], .size = 2 * PAGE_SIZE, .flags = REGION_READ | REGION_EXEC, .mayHave = REGION_ACCESS};
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceAddSpecial(space, DATA, &data), 0);
    REQUIRE_EQUAL(addressSpaceAddSpecial(space, HERE, &code), 0);
    return space;
}

// The space gone with all it took, the image's pages never freed and as they were.
static void finishSpecials(struct AddressSpace *space) {
    fakeSpaceCheckRegions(space);
    addressSpacePut(space);
    CHECK_EQUAL(fakePhysicalHeld(&fakeSpaces.physical), FAKE_SPACE_KERNEL_PAGES + IMAGE_PAGES);
    CHECK_EQUAL(fakeSpaces.regionsFreed, fakeSpaces.regionsMade);
    CHECK_EQUAL(*imageByte(data.physical), 0xd0);
    CHECK_EQUAL(*imageByte(code.physical), 0xc0);
    CHECK_EQUAL(*imageByte(code.physical + PAGE_SIZE), 0xc1);
}

static void touch(struct AddressSpace *space) {
    mmapPopulate(space, DATA, IMAGE_PAGES * PAGE_SIZE);
}

// Linux counts the vDSO's pages as file pages; the program's copy of one takes its place.
TEST(specialPagesCountAsHeld) {
    struct AddressSpace *space = spaceWithSpecials();
    touch(space);
    CHECK_EQUAL(space->heldPages, 3u);
    REQUIRE_EQUAL(mprotectIgnoringFaults(space, HERE, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, HERE, WRITE_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(space->heldPages, 3u);
    REQUIRE_EQUAL(adviseRange(space, HERE, PAGE_SIZE, MADV_DONTNEED), 0);
    CHECK_EQUAL(space->heldPages, 2u);
    REQUIRE_EQUAL(addressSpaceUnmap(space, HERE, 2 * PAGE_SIZE), 0);
    CHECK_EQUAL(space->heldPages, 1u);
    finishSpecials(space);
}

TEST(specialPagesAreTheKernelsOwn) {
    struct AddressSpace *space = spaceWithSpecials();
    REQUIRE_EQUAL(addressSpaceFault(space, DATA + 8, READ_FAULT), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, page(1), READ_FAULT), FAULT_HANDLED);
    struct PageTranslation translation = fakeSpaceTranslate(space, DATA);
    CHECK_EQUAL(translation.physical, data.physical);
    CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_USER), PAGE_NO_EXECUTE | PAGE_USER);
    translation = fakeSpaceTranslate(space, page(1));
    CHECK_EQUAL(translation.physical, code.physical + PAGE_SIZE);
    CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_USER), PAGE_USER);
    CHECK(!isMapped(space, 0));
    CHECK_EQUAL(addressSpaceFault(space, DATA, WRITE_FAULT), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, HERE, WRITE_FAULT), FAULT_ACCESS_ERROR);
    finishSpecials(space);
}

// Made writable, the mapped page stays the kernel's and read-only until it is written; one not mapped is copied too.
TEST(aWrittenSpecialPageIsAProgramsCopy) {
    struct AddressSpace *space = spaceWithSpecials();
    REQUIRE_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_HANDLED);
    REQUIRE_EQUAL(mprotectIgnoringFaults(space, HERE, 2 * PAGE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC), 0);
    struct PageTranslation translation = fakeSpaceTranslate(space, page(0));
    CHECK_EQUAL(translation.physical, code.physical);
    CHECK_EQUAL(translation.flags & PAGE_WRITE, 0u);
    for (uint64_t index = 0; index < 2; index++) {
        REQUIRE_EQUAL(addressSpaceFault(space, page(index), WRITE_FAULT), FAULT_HANDLED);
        translation = fakeSpaceTranslate(space, page(index));
        CHECK(translation.physical != code.physical + index * PAGE_SIZE);
        CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE), PAGE_WRITE);
        CHECK_EQUAL(*fakeSpaceByte(space, page(index)), 0xc0 + index);
        *fakeSpaceByte(space, page(index)) = 0xcc;
    }
    // The copy dropped, the kernel's page is back.
    REQUIRE_EQUAL(adviseRange(space, HERE, PAGE_SIZE, MADV_DONTNEED), 0);
    REQUIRE_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(fakeSpaceTranslate(space, page(0)).physical, code.physical);
    finishSpecials(space);
}

TEST(aSpecialMappingsRightsAreLimited) {
    struct AddressSpace *space = spaceWithSpecials();
    touch(space);
    CHECK_EQUAL(mprotectIgnoringFaults(space, DATA, PAGE_SIZE, PROT_READ | PROT_WRITE), -EACCES);
    CHECK_EQUAL(mprotectIgnoringFaults(space, DATA, PAGE_SIZE, PROT_READ | PROT_EXEC), -EACCES);
    CHECK_EQUAL(mprotectIgnoringFaults(space, DATA, PAGE_SIZE, PROT_NONE), 0);
    CHECK_EQUAL(addressSpaceFault(space, DATA, READ_FAULT), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(mprotectIgnoringFaults(space, DATA, PAGE_SIZE, PROT_READ), 0);
    CHECK_EQUAL(fakeSpaceTranslate(space, DATA).physical, data.physical);
    finishSpecials(space);
}

TEST(aSpecialMappingIsNeverCut) {
    struct AddressSpace *space = spaceWithSpecials();
    touch(space);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, AWAY, 4 * PAGE_SIZE, RW), 0);
    CHECK_EQUAL(addressSpaceUnmap(space, page(0), PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceUnmap(space, page(1), PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceUnmap(space, DATA, 2 * PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(addressSpaceMapRegion(space, page(1), 2 * PAGE_SIZE, RW), -EINVAL);
    CHECK_EQUAL(mprotectIgnoringFaults(space, page(1), PAGE_SIZE, PROT_READ), -EINVAL);
    CHECK_EQUAL(mprotectIgnoringFaults(space, page(0), PAGE_SIZE, PROT_READ), -EINVAL);
    CHECK_EQUAL(adviseRange(space, page(1), PAGE_SIZE, MADV_DONTFORK), -EINVAL);
    const struct MremapRequest requests[] = {
        // A part moved, from either end; shrunk; something else moved over a part.
        {page(0), PAGE_SIZE, PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, AWAY + PAGE_SIZE},
        {page(1), PAGE_SIZE, PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, AWAY + PAGE_SIZE},
        {page(0), 2 * PAGE_SIZE, PAGE_SIZE, 0, 0},
        {page(0), 2 * PAGE_SIZE, PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, AWAY},
        {AWAY, PAGE_SIZE, PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, page(1)},
        {AWAY, PAGE_SIZE, PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, page(0)},
    };
    for (size_t index = 0; index < sizeof requests / sizeof requests[0]; index++) {
        CHECK_EQUAL(mremapIgnoringPopulate(space, &requests[index]), -EINVAL);
    }
    checkPages(space, 0, 2, CODE_FLAGS);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 3u);
    CHECK(isMapped(space, 0) && isMapped(space, 1));
    // Whole, it goes, the kernel's pages staying.
    CHECK_EQUAL(addressSpaceUnmap(space, DATA, 3 * PAGE_SIZE), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 1u);
    finishSpecials(space);
}

// Like flags or not, nothing joins it; it neither grows nor is doubled.
TEST(aSpecialMappingKeepsItsSize) {
    struct AddressSpace *space = spaceWithSpecials();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(2), PAGE_SIZE, CODE_FLAGS), 0);
    checkPages(space, 0, 2, CODE_FLAGS);
    checkPages(space, 2, 3, CODE_FLAGS);
    REQUIRE_EQUAL(addressSpaceUnmap(space, page(2), PAGE_SIZE), 0);
    CHECK_EQUAL(addressSpaceExtend(space, page(2), PAGE_SIZE), -EINVAL);
    const struct MremapRequest grown = {page(0), 2 * PAGE_SIZE, 3 * PAGE_SIZE, MREMAP_MAYMOVE, 0};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &grown), -EFAULT);
    const struct MremapRequest doubled = {page(0), 2 * PAGE_SIZE, 2 * PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_DONTUNMAP, 0};
    CHECK_EQUAL(mremapIgnoringPopulate(space, &doubled), -EINVAL);
    CHECK_EQUAL(adviseRange(space, HERE, 2 * PAGE_SIZE, MADV_FREE), -EINVAL);
    CHECK_EQUAL(adviseRange(space, DATA, PAGE_SIZE, MADV_DODUMP), -EINVAL);
    // Advice changing the flags keeps it apart too: the same on both, no join.
    CHECK_EQUAL(adviseRange(space, DATA, 3 * PAGE_SIZE, MADV_DONTFORK), 0);
    CHECK_EQUAL(fakeSpaceCheckRegions(space), 2u);
    finishSpecials(space);
}

// Moved whole, a page not touched before comes from the kernel's image at the new place.
TEST(aMovedSpecialMappingShowsTheSamePages) {
    struct AddressSpace *space = spaceWithSpecials();
    REQUIRE_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_HANDLED);
    const struct MremapRequest move = {HERE, 2 * PAGE_SIZE, 2 * PAGE_SIZE, MREMAP_MAYMOVE | MREMAP_FIXED, AWAY};
    REQUIRE_EQUAL(mremapIgnoringPopulate(space, &move), (int64_t)AWAY);
    CHECK_EQUAL(addressSpaceFault(space, HERE, READ_FAULT), FAULT_MAP_ERROR);
    REQUIRE_EQUAL(addressSpaceFault(space, AWAY + PAGE_SIZE, READ_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(fakeSpaceTranslate(space, AWAY).physical, code.physical);
    CHECK_EQUAL(fakeSpaceTranslate(space, AWAY + PAGE_SIZE).physical, code.physical + PAGE_SIZE);
    CHECK_EQUAL(addressSpaceUnmap(space, AWAY, PAGE_SIZE), -EINVAL);
    finishSpecials(space);
}
