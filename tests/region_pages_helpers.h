// A fake space (address_space_helpers.h) with one region at HERE, its pages named by index: for the tests of calls that
// change regions and their pages (tests/mprotect_test.c, tests/madvise_test.c, tests/mlock_test.c and others).
#pragma once

#include "address_space_helpers.h"
#include "arch/paging.h"
#include "mm/madvise.h"
#include "mm/mprotect.h"
#include "mm/mremap.h"
#include "test.h"

#include <stdint.h>

static constexpr uint64_t HERE = 0x10000000;
static constexpr enum RegionFlags RW = REGION_READ | REGION_WRITE | REGION_ACCOUNT;
// MAP_DROPPABLE's flags, as mmap gives them.
static constexpr enum RegionFlags DROPPABLE =
    REGION_READ | REGION_WRITE | REGION_NO_RESERVE | REGION_WIPE_ON_FORK | REGION_DONT_DUMP | REGION_DROPPABLE;
static constexpr uint64_t READ_FAULT = PAGE_FAULT_USER;
static constexpr uint64_t WRITE_FAULT = PAGE_FAULT_WRITE | PAGE_FAULT_USER;

static inline uint64_t page(uint64_t index) {
    return HERE + index * PAGE_SIZE;
}

// A space with one region of count pages at HERE.
static inline struct AddressSpace *spaceWith(uint64_t count, enum RegionFlags flags) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, HERE, count * PAGE_SIZE, flags), 0);
    return space;
}

// The page written by the program: value in its first byte.
static inline void writePage(struct AddressSpace *space, uint64_t index, unsigned char value) {
    REQUIRE_EQUAL(addressSpaceFault(space, page(index), WRITE_FAULT), FAULT_HANDLED);
    *fakeSpaceByte(space, page(index)) = value;
}

// madvise(2), its page faults not looked at.
static inline int adviseRange(struct AddressSpace *space, uint64_t start, uint64_t length, int advice) {
    uint64_t faults = 0;
    return madviseRange(space, start, length, advice, &faults);
}

// mprotect(2), the page faults of a locked region's populate not looked at.
static inline int mprotectIgnoringFaults(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t prot) {
    uint64_t faults = 0;
    return mprotectChange(space, start, length, prot, &faults);
}

// mremap(2), what a locked block's growth would fault in not looked at.
static inline int64_t mremapIgnoringPopulate(struct AddressSpace *space, const struct MremapRequest *request) {
    struct PopulateRange populate = {};
    return mremapChange(space, request, &populate);
}

static inline void checkPages(const struct AddressSpace *space, uint64_t first, uint64_t end, enum RegionFlags flags) {
    fakeSpaceCheckRegion(space, page(first), page(first), page(end), flags);
}

static inline bool isMapped(const struct AddressSpace *space, uint64_t index) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, page(index), &translation) == 0;
}

// Every page the space took is given back at its end, none twice (the fake allocator fails a second free).
static inline void finish(struct AddressSpace *space) {
    fakeSpaceCheckRegions(space);
    addressSpacePut(space);
    CHECK_EQUAL(fakePhysicalHeld(&fakeSpaces.physical), FAKE_SPACE_KERNEL_PAGES);
    CHECK_EQUAL(fakeSpaces.regionsFreed, fakeSpaces.regionsMade);
}
