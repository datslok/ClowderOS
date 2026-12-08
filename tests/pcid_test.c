// PCID (arch/pcid.h) against a pretend CPU whose TLB keeps entries by number, as the SDM's 4.10 says a real one may: an
// entry once read stays until something flushes it, so any flush forgotten shows as an old value read. The entries'
// assembly (arch/asm.h's table switches) is played by enterUser and enterKernel.
#include "arch/pcid.h"
#include "test.h"

#include <string.h>

static constexpr unsigned USER_PAGES = 3;
static constexpr unsigned KERNEL_PAGES = 2;
static constexpr unsigned PAGES = USER_PAGES + KERNEL_PAGES;
// More than the slots, so they are taken over.
static constexpr unsigned SPACES = 9;
static constexpr unsigned NUMBERS = 4096;
static constexpr uint64_t ROOT_STEP = 0x2000;

// A space as the page tables have it: what each user page holds.
struct FakeSpace {
    uint64_t id;
    uint64_t generation;
    uint64_t root;
    uint64_t pages[USER_PAGES];
};

static struct {
    struct PcidCpu cpu;
    struct PcidCore core;
    struct FakeSpace spaces[SPACES];
    uint64_t kernelPages[KERNEL_PAGES];
    uint64_t lastId;
    uint64_t lastValue;
    uint64_t cr3;
    // By number, then by page: 0 for no entry. Global entries apart, the same for every number.
    uint64_t entries[NUMBERS][PAGES];
    uint64_t globals[KERNEL_PAGES];
    unsigned cr3Writes;
    unsigned flushes;
    unsigned pageFlushes;
} fake;

static uint64_t numberNow(void) {
    return fake.cpu.pcid ? fake.cr3 % NUMBERS : 0;
}

static void writeCr3(void *, uint64_t value) {
    fake.cr3Writes++;
    bool keep = (value & CR3_KEEP_TLB) != 0;
    // Without PCID the bit is reserved, and faults.
    REQUIRE(!keep || fake.cpu.pcid);
    fake.cr3 = value & ~CR3_KEEP_TLB;
    if (!keep) {
        fake.flushes++;
        memset(fake.entries[numberNow()], 0, sizeof(fake.entries[0]));
    }
}

static void invalidatePage(void *, uint64_t virtual) {
    fake.pageFlushes++;
    uint64_t page = virtual / PAGE_SIZE;
    REQUIRE(page < PAGES);
    fake.entries[numberNow()][page] = 0;
    if (page >= USER_PAGES) {
        fake.globals[page - USER_PAGES] = 0;
    }
}

static void invalidatePageOf(void *, uint64_t number, uint64_t virtual) {
    REQUIRE(fake.cpu.pcid && fake.cpu.invpcid && number < NUMBERS);
    fake.entries[number][virtual / PAGE_SIZE] = 0;
}

static void makeSpace(unsigned index) {
    struct FakeSpace *space = &fake.spaces[index];
    // The root's page used again, as the allocator would.
    *space = (struct FakeSpace){.id = ++fake.lastId, .root = (index + 1) * ROOT_STEP};
    for (unsigned page = 0; page < USER_PAGES; page++) {
        space->pages[page] = ++fake.lastValue;
    }
}

static void start(bool pcid, bool invpcid, bool isolated) {
    memset(&fake, 0, sizeof(fake));
    fake.cpu = (struct PcidCpu){
        .pcid = pcid,
        .invpcid = invpcid,
        .isolated = isolated,
        .writeCr3 = writeCr3,
        .invalidatePage = invalidatePage,
        .invalidatePageOf = invalidatePageOf,
    };
    for (unsigned index = 0; index < SPACES; index++) {
        makeSpace(index);
    }
    for (unsigned page = 0; page < KERNEL_PAGES; page++) {
        fake.kernelPages[page] = ++fake.lastValue;
    }
}

static void load(unsigned index) {
    struct FakeSpace *space = &fake.spaces[index];
    pcidLoad(&fake.cpu, &fake.core, space->root, space->id, space->generation);
}

static bool isLoaded(unsigned index) {
    return fake.core.slots[fake.core.loaded].spaceId == fake.spaces[index].id;
}

static void enterUser(void) {
    if (fake.cpu.isolated) {
        uint64_t value = fake.core.userTable ^ fake.core.userFlush;
        fake.core.userFlush = 0;
        writeCr3(nullptr, value);
    }
}

static void enterKernel(void) {
    if (fake.cpu.isolated) {
        writeCr3(nullptr,
                 (fake.cr3 & ~(uint64_t)(CR3_USER_TABLE | CR3_USER_NUMBER)) | (fake.cpu.pcid ? CR3_KEEP_TLB : 0));
    }
}

// What the CPU reads at page in space's tables: its entry's, else the table's, kept from then on.
static uint64_t readPage(const struct FakeSpace *space, unsigned page) {
    bool kernel = page >= USER_PAGES;
    uint64_t *entry =
        kernel && !fake.cpu.isolated ? &fake.globals[page - USER_PAGES] : &fake.entries[numberNow()][page];
    if (*entry == 0) {
        *entry = kernel ? fake.kernelPages[page - USER_PAGES] : space->pages[page];
    }
    return *entry;
}

static void checkReads(unsigned index) {
    const struct FakeSpace *space = &fake.spaces[index];
    CHECK_EQUAL(fake.cr3 / PAGE_SIZE * PAGE_SIZE, space->root);
    for (unsigned page = 0; page < PAGES; page++) {
        REQUIRE_EQUAL(readPage(space, page),
                      page < USER_PAGES ? space->pages[page] : fake.kernelPages[page - USER_PAGES]);
    }
    enterUser();
    CHECK_EQUAL(fake.cr3 / PAGE_SIZE * PAGE_SIZE, space->root + (fake.cpu.isolated ? PAGE_SIZE : 0));
    for (unsigned page = 0; page < USER_PAGES; page++) {
        REQUIRE_EQUAL(readPage(space, page), space->pages[page]);
    }
    enterKernel();
    CHECK_EQUAL(fake.cr3 / PAGE_SIZE * PAGE_SIZE, space->root);
}

// A page changed, as by munmap and mmap; here tells this core, else another core did it.
static void changePage(unsigned index, unsigned page, bool here, bool whole) {
    struct FakeSpace *space = &fake.spaces[index];
    space->pages[page] = ++fake.lastValue;
    space->generation++;
    if (here) {
        const struct PcidChange change = {
            .spaceId = space->id, .generation = space->generation, .start = page * PAGE_SIZE, .pages = whole ? 0 : 1};
        pcidFlush(&fake.cpu, &fake.core, &change);
    }
}

static void changeKernelPage(unsigned page) {
    fake.kernelPages[page] = ++fake.lastValue;
    pcidFlushKernelPage(&fake.cpu, &fake.core, (USER_PAGES + page) * PAGE_SIZE);
}

static uint32_t draw(uint32_t *state, uint32_t below) {
    *state = *state * 1664525 + 1013904223;
    return (*state >> 16) % below;
}

// Programs switched between, their pages changed here and elsewhere, the kernel's too, programs ended and new ones made
// at the same root: every read, the kernel's and the program's, must be what the tables hold.
static void runRandomly(uint32_t seed) {
    uint32_t state = seed;
    unsigned current = 0;
    load(current);
    for (unsigned step = 0; step < 20'000; step++) {
        unsigned other = draw(&state, SPACES);
        unsigned page = draw(&state, USER_PAGES);
        switch (draw(&state, 7)) {
        case 0:
        case 1:
            current = other;
            break;
        case 2:
            changePage(current, page, true, false);
            break;
        case 3:
            changePage(current, page, true, true);
            break;
        case 4:
            // A space another core runs, or this one's while its thread ran elsewhere.
            changePage(other, page, draw(&state, 2) == 0 && other != current, false);
            break;
        case 5:
            changeKernelPage(draw(&state, KERNEL_PAGES));
            break;
        default:
            if (other != current) {
                makeSpace(other);
            }
            break;
        }
        load(current);
        // Not at every step, so flushes pile up unserved.
        if (draw(&state, 3) != 0) {
            checkReads(current);
        }
    }
}

TEST(noStaleEntryIsEverReadWhateverTheCpuHas) {
    for (unsigned kind = 0; kind < 8; kind++) {
        start((kind & 1) != 0, (kind & 2) != 0, (kind & 4) != 0);
        runRandomly(kind + 1);
    }
}

// Six programs taking turns: each flushed as it first loads, none after. A seventh takes a slot over.
TEST(sixSpacesKeepTheirEntriesOverSwitches) {
    for (unsigned isolated = 0; isolated < 2; isolated++) {
        start(true, true, isolated != 0);
        for (unsigned index = 0; index < PCID_SLOTS; index++) {
            load(index);
            checkReads(index);
        }
        fake.flushes = 0;
        for (unsigned index = 0; index < PCID_SLOTS; index++) {
            load(index);
            checkReads(index);
        }
        CHECK_EQUAL(fake.flushes, 0u);
        load(PCID_SLOTS);
        CHECK_EQUAL(fake.flushes, 1u);
        checkReads(PCID_SLOTS);
        fake.flushes = 0;
        load(PCID_SLOTS - 1);
        CHECK_EQUAL(fake.flushes, 0u);
        load(0);
        CHECK_EQUAL(fake.flushes, 1u);
    }
}

// Number 0 is the boot's, before any space; the program's number is its kernel side's with bit 11 set, as Linux's.
TEST(aSpacesNumbersAreItsSlotPlusOneAndThatPlus2048) {
    start(true, true, true);
    load(3);
    CHECK_EQUAL(fake.cr3, fake.spaces[3].root | 1);
    enterUser();
    CHECK_EQUAL(fake.cr3, (fake.spaces[3].root + PAGE_SIZE) | 2049);
    enterKernel();
    load(5);
    CHECK_EQUAL(fake.cr3, fake.spaces[5].root | 2);
}

TEST(withoutPcidEveryOtherSpaceIsAFlushAndNoNumber) {
    start(false, false, false);
    load(0);
    load(1);
    load(0);
    CHECK_EQUAL(fake.flushes, 3u);
    CHECK_EQUAL(fake.cr3, fake.spaces[0].root);
}

// A program's own unmap flushes a page and leaves its slot up to date: no flush when it comes back, nor a CR3 write
// where a kernel thread ran in between.
TEST(aChangeFlushedHereCostsNoFlushLater) {
    start(true, true, true);
    load(0);
    checkReads(0);
    fake.flushes = 0;
    changePage(0, 1, true, false);
    CHECK_EQUAL(fake.pageFlushes, 1u);
    unsigned writes = fake.cr3Writes;
    load(0);
    CHECK_EQUAL(fake.cr3Writes, writes);
    load(1);
    fake.flushes = 0;
    load(0);
    checkReads(0);
    CHECK_EQUAL(fake.flushes, 0u);
}

// A page flushed alone when a change before it was missed would leave that one's entry: the whole space goes.
TEST(aPageFlushAfterAMissedChangeFlushesTheSpace) {
    start(true, true, true);
    load(0);
    checkReads(0);
    changePage(0, 0, false, false);
    changePage(0, 1, true, false);
    checkReads(0);
    CHECK_EQUAL(fake.pageFlushes, 0u);
}

// Without INVPCID the program's side is flushed whole, once, on the way out; a switch away in between keeps it owed.
TEST(withoutInvpcidTheProgramsSideIsFlushedOnTheWayOut) {
    start(true, false, true);
    load(0);
    checkReads(0);
    load(1);
    checkReads(1);
    load(0);
    changePage(0, 1, true, false);
    load(1);
    fake.flushes = 0;
    checkReads(1);
    CHECK_EQUAL(fake.flushes, 0u);
    load(0);
    CHECK_EQUAL(fake.flushes, 0u);
    checkReads(0);
    CHECK_EQUAL(fake.flushes, 1u);
    checkReads(0);
    CHECK_EQUAL(fake.flushes, 1u);
}

// Another space's change told to a core that has not loaded it flushes nothing: its generation does at the next load.
TEST(aChangeInASpaceNotLoadedFlushesNothingNow) {
    start(true, true, true);
    load(0);
    load(1);
    unsigned writes = fake.cr3Writes;
    changePage(0, 1, true, false);
    CHECK(!isLoaded(0));
    CHECK_EQUAL(fake.cr3Writes, writes);
    CHECK_EQUAL(fake.pageFlushes, 0u);
}

// The kernel's pages are global without isolation, so one invlpg reaches every number; with it the other slots go.
TEST(aKernelPagesFlushCostsTheOtherSlotsOnlyWithIsolation) {
    for (unsigned isolated = 0; isolated < 2; isolated++) {
        start(true, true, isolated != 0);
        load(0);
        load(1);
        changeKernelPage(0);
        fake.flushes = 0;
        load(1);
        CHECK_EQUAL(fake.flushes, 0u);
        load(0);
        CHECK_EQUAL(fake.flushes, isolated);
        load(1);
        CHECK_EQUAL(fake.flushes, isolated);
    }
}
