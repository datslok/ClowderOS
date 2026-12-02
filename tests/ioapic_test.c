#include "arch/apic.h"
#include "irq/ioapic.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <string.h>

// A fake IOAPIC: its registers, the entries' read-only bits as the chip keeps them, and every write in order.
static constexpr unsigned FAKE_PINS_MOST = 120;
static constexpr size_t FAKE_WRITES_MOST = 1024;

struct FakeIoApic {
    uint32_t id;
    uint32_t version;
    uint32_t arbitration;
    unsigned pins;
    // The ID register ignores writes, as some chips' does.
    bool idFixed;
    bool allOnes;
    uint64_t entries[FAKE_PINS_MOST];
    // A remote IRR no EOI clears.
    bool irrStuck[FAKE_PINS_MOST];
    struct {
        uint8_t reg;
        uint32_t value;
    } writes[FAKE_WRITES_MOST];
    size_t writeCount;
    unsigned reads;
    unsigned eoiCount;
    // Once set, the chip's lock: every register access after must hold it with interrupts off, else it is counted.
    const struct SpinLock *lock;
    unsigned unguarded;
};

static void checkGuarded(struct FakeIoApic *fake) {
    if (fake->lock != nullptr && (fake->lock->value != SPIN_LOCKED || fakeInterruptsOn)) {
        fake->unguarded++;
    }
}

static struct FakeIoApic fakes[4];

static uint32_t fakeRead(void *context, uint8_t reg) {
    struct FakeIoApic *fake = context;
    checkGuarded(fake);
    fake->reads++;
    if (fake->allOnes) {
        return UINT32_MAX;
    }
    if (reg == IOAPIC_REGISTER_ID) {
        return fake->id << 24;
    }
    if (reg == IOAPIC_REGISTER_VERSION) {
        return fake->version | (fake->pins - 1) << 16;
    }
    if (reg == IOAPIC_REGISTER_ARBITRATION) {
        return fake->arbitration;
    }
    unsigned pin = (reg - IOAPIC_REGISTER_TABLE) / 2;
    return reg % 2 == 0 ? (uint32_t)fake->entries[pin] : (uint32_t)(fake->entries[pin] >> 32);
}

static void clearIrr(struct FakeIoApic *fake, unsigned pin) {
    if (!fake->irrStuck[pin]) {
        fake->entries[pin] &= ~(uint64_t)IOAPIC_REMOTE_IRR;
    }
}

// The remote IRR is read-only and survives writes; an edge entry has none (the 82093AA's way of ending one).
static void fakeWrite(void *context, uint8_t reg, uint32_t value) {
    struct FakeIoApic *fake = context;
    checkGuarded(fake);
    if (fake->writeCount < FAKE_WRITES_MOST) {
        fake->writes[fake->writeCount].reg = reg;
        fake->writes[fake->writeCount].value = value;
        fake->writeCount++;
    }
    if (reg == IOAPIC_REGISTER_ID) {
        if (!fake->idFixed) {
            fake->id = value >> 24 & 0xff;
        }
        return;
    }
    unsigned pin = (reg - IOAPIC_REGISTER_TABLE) / 2;
    if (reg % 2 == 1) {
        fake->entries[pin] = (fake->entries[pin] & UINT32_MAX) | (uint64_t)value << 32;
        return;
    }
    uint64_t irr = fake->entries[pin] & IOAPIC_REMOTE_IRR;
    fake->entries[pin] = (fake->entries[pin] & ~(uint64_t)UINT32_MAX) | (value & ~IOAPIC_REMOTE_IRR) | irr;
    if ((value & APIC_LEVEL_TRIGGERED) == 0) {
        clearIrr(fake, pin);
    }
}

static void fakeEoi(void *context, uint8_t vector) {
    struct FakeIoApic *fake = context;
    fake->eoiCount++;
    for (unsigned pin = 0; pin < fake->pins; pin++) {
        uint64_t entry = fake->entries[pin];
        if ((entry & APIC_VECTOR_MASK) == vector && (entry & APIC_LEVEL_TRIGGERED) != 0) {
            clearIrr(fake, pin);
        }
    }
}

static const struct IoApicOps FAKE_OPS = {.read = fakeRead, .write = fakeWrite, .eoi = fakeEoi};

// Each chip at 0xfec00000 + 0x1000 n is fakes[n]; mapping anything else fails.
static constexpr uint32_t FAKE_ADDRESS = 0xfec00000;
static unsigned mapCount;
static unsigned unmapCount;

static int fakeMap(uint64_t physical, void **window) {
    uint64_t index = (physical - FAKE_ADDRESS) / 0x1000;
    if (physical < FAKE_ADDRESS || index >= sizeof(fakes) / sizeof(fakes[0])) {
        return -ENOMEM;
    }
    mapCount++;
    *window = &fakes[index];
    return 0;
}

static void fakeUnmap(const void *) {
    unmapCount++;
}

static const struct IoApicAccess FAKE_ACCESS = {.ops = &FAKE_OPS, .map = fakeMap, .unmap = fakeUnmap};

// QEMU's chip: ID 0, version 0x20, 24 pins.
static void fakeReset(void) {
    memset(fakes, 0, sizeof(fakes));
    for (size_t i = 0; i < sizeof(fakes) / sizeof(fakes[0]); i++) {
        fakes[i] = (struct FakeIoApic){.id = (uint32_t)i, .version = 0x20, .pins = 24};
    }
    mapCount = 0;
    unmapCount = 0;
}

static struct IoApic chips[4];
static struct IoApicSet set;

static void setReset(size_t capacity) {
    fakeReset();
    set = (struct IoApicSet){.chips = chips, .capacity = capacity};
}

static struct LogConsole console = {.write = collectWrite};
static struct Collected collected;

static bool hasLine(const char *text) {
    return strstr(collected.text, text) != nullptr;
}

static int registerChip(uint8_t id, uint32_t address, uint32_t gsiBase) {
    collectFromNow(&kernelLog, &console, &collected);
    struct MadtIoApic entry = {.id = id, .address = address, .gsiBase = gsiBase};
    int error = ioApicRegister(&set, &entry, &FAKE_ACCESS);
    logRemoveConsole(&kernelLog, &console);
    return error;
}

TEST(ioApicRegistersAndLogsAsLinux) {
    setReset(4);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    REQUIRE_EQUAL(set.count, 1u);
    CHECK_EQUAL(set.chips[0].id, 0u);
    CHECK_EQUAL(set.chips[0].version, 0x20u);
    CHECK_EQUAL(set.chips[0].gsiBase, 0u);
    CHECK_EQUAL(set.chips[0].gsiEnd, 23u);
    CHECK(set.chips[0].context == &fakes[0]);
    CHECK(hasLine("] IOAPIC[0]: apic_id 0, version 32, address 0xfec00000, GSI 0-23\n"));
}

// AM5's two chips (docs/research/APIC.md): the second's GSIs follow the first's.
TEST(ioApicRegistersASecondChip) {
    setReset(4);
    fakes[0].version = 0x21;
    fakes[1].version = 0x21;
    fakes[1].pins = 32;
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    REQUIRE_EQUAL(registerChip(1, FAKE_ADDRESS + 0x1000, 24), 0);
    CHECK(hasLine("] IOAPIC[1]: apic_id 1, version 33, address 0xfec01000, GSI 24-55\n"));
}

TEST(ioApicRefusesAZeroAddress) {
    setReset(4);
    CHECK_EQUAL(registerChip(0, 0, 0), -EINVAL);
    CHECK(hasLine("] Bogus (zero) I/O APIC address found, skipping!\n"));
    CHECK_EQUAL(set.count, 0u);
    CHECK_EQUAL(mapCount, 0u);
}

TEST(ioApicRefusesAnAddressTaken) {
    setReset(4);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    CHECK_EQUAL(registerChip(1, FAKE_ADDRESS, 24), -EEXIST);
    CHECK(hasLine("] address 0xfec00000 conflicts with IOAPIC0\n"));
    CHECK_EQUAL(set.count, 1u);
}

TEST(ioApicRefusesRegistersOfAllOnes) {
    setReset(4);
    fakes[0].allOnes = true;
    CHECK_EQUAL(registerChip(0, FAKE_ADDRESS, 0), -ENODEV);
    CHECK(hasLine("] I/O APIC 0xfec00000 registers return all ones, skipping!\n"));
    CHECK_EQUAL(set.count, 0u);
    CHECK_EQUAL(unmapCount, 1u);
}

TEST(ioApicRefusesOverlappingGsis) {
    setReset(4);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    CHECK_EQUAL(registerChip(1, FAKE_ADDRESS + 0x1000, 20), -ENOSPC);
    CHECK(hasLine("] GSI range [20-43] for new IOAPIC conflicts with GSI[0-23]\n"));
    CHECK_EQUAL(set.count, 1u);
    CHECK_EQUAL(unmapCount, 1u);
}

// Linux checks only the new range's ends against the old one, so a range around another passes there.
TEST(ioApicRefusesARangeAroundAnother) {
    setReset(4);
    fakes[0].pins = 4;
    fakes[1].pins = 24;
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 8), 0);
    CHECK_EQUAL(registerChip(1, FAKE_ADDRESS + 0x1000, 0), -ENOSPC);
    CHECK(hasLine("] GSI range [0-23] for new IOAPIC conflicts with GSI[8-11]\n"));
}

TEST(ioApicRefusesPastItsCapacity) {
    setReset(1);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    CHECK_EQUAL(registerChip(1, FAKE_ADDRESS + 0x1000, 24), -ENOSPC);
    CHECK(hasLine("] Max # of I/O APICs (1) exceeded (found 1), skipping\n"));
    CHECK_EQUAL(mapCount, 1u);
}

TEST(ioApicPassesOnTheMapsError) {
    setReset(4);
    CHECK_EQUAL(registerChip(0, FAKE_ADDRESS + 0x10000, 0), -ENOMEM);
    CHECK_EQUAL(set.count, 0u);
}

// Linux's io_apic_unique_id on 64-bit: the MADT's ID when free, else the chip's own when free, else the first free.
TEST(ioApicKeepsTheMadtsIdWhenFree) {
    setReset(4);
    fakes[0].id = 7;
    REQUIRE_EQUAL(registerChip(2, FAKE_ADDRESS, 0), 0);
    CHECK_EQUAL(set.chips[0].id, 2u);
}

TEST(ioApicTakesTheChipsIdWhenTheMadtsIsUsed) {
    setReset(4);
    fakes[1].id = 7;
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS + 0x1000, 24), 0);
    CHECK_EQUAL(set.chips[1].id, 7u);
    CHECK_EQUAL(fakes[1].writeCount, 0u);
}

TEST(ioApicWritesTheFirstFreeIdWhenBothAreUsed) {
    setReset(4);
    fakes[0].id = 0;
    fakes[1].id = 0;
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS + 0x1000, 24), 0);
    CHECK_EQUAL(set.chips[1].id, 1u);
    CHECK_EQUAL(fakes[1].id, 1u);
}

// Linux's BUG_ON when the ID does not take; a warning here, the ID the chip reads kept.
TEST(ioApicWarnsOfAnIdThatDoesNotTake) {
    setReset(4);
    fakes[1].id = 0;
    fakes[1].idFixed = true;
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS, 0), 0);
    REQUIRE_EQUAL(registerChip(0, FAKE_ADDRESS + 0x1000, 24), 0);
    CHECK(hasLine("] IOAPIC[1]: apic_id 1 written, the chip kept 0\n"));
    CHECK_EQUAL(set.chips[1].id, 0u);
}

static uint64_t entry(uint32_t low, uint8_t destination) {
    return (uint64_t)destination << 56 | low;
}

static struct IoApic *qemuChip(void) {
    setReset(4);
    registerChip(0, FAKE_ADDRESS, 0);
    fakes[0].writeCount = 0;
    return &set.chips[0];
}

static void clearChip(struct IoApic *chip) {
    collectFromNow(&kernelLog, &console, &collected);
    ioApicClear(chip);
    logRemoveConsole(&kernelLog, &console);
}

// Select-then-access is two accesses: another core's between them would hit the wrong register. Every pin change,
// on a new chip and on one without the EOI register, holds the chip's lock with interrupts off; the EOI register,
// one store, needs none.
TEST(ioApicChangesPinsOnlyUnderTheChipsLock) {
    for (unsigned version = 0x11; version <= 0x20; version += 0x0f) {
        setReset(4);
        fakes[0].version = version;
        registerChip(0, FAKE_ADDRESS, 0);
        struct IoApic *chip = &set.chips[0];
        fakes[0].lock = &chip->lock;
        fakes[0].entries[9] = 0x39 | APIC_LEVEL_TRIGGERED | IOAPIC_REMOTE_IRR;
        clearChip(chip);
        ioApicSetRoute(chip, 4, &(struct IoApicRoute){.vector = 0x21, .level = true});
        ioApicMask(chip, 4, false);
        ioApicMask(chip, 4, true);
        ioApicEndLevel(chip, 4, 0x21);
        CHECK_EQUAL(fakes[0].unguarded, 0u);
        CHECK_EQUAL(chip->lock.value, 0u);
        CHECK(fakeInterruptsOn);
    }
}

TEST(ioApicClearsEveryPinToMasked) {
    struct IoApic *chip = qemuChip();
    for (unsigned pin = 0; pin < 24; pin++) {
        fakes[0].entries[pin] = entry(0x30 + pin, 1);
    }
    clearChip(chip);
    for (unsigned pin = 0; pin < 24; pin++) {
        CHECK_EQUAL(fakes[0].entries[pin], (uint64_t)APIC_LVT_MASKED);
    }
}

TEST(ioApicLeavesSmiPinsAlone) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[5] = IOAPIC_DELIVERY_SMI;
    clearChip(chip);
    CHECK_EQUAL(fakes[0].entries[5], (uint64_t)IOAPIC_DELIVERY_SMI);
    CHECK_EQUAL(fakes[0].entries[4], (uint64_t)APIC_LVT_MASKED);
}

// The cleared entry's low word goes first, so the mask is up before the destination changes (ioapic_mask_entry).
TEST(ioApicClearsTheLowWordFirst) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[3] = entry(0x41 | APIC_LVT_MASKED, 1);
    clearChip(chip);
    int low = -1;
    int high = -1;
    for (size_t i = 0; i < fakes[0].writeCount; i++) {
        if (fakes[0].writes[i].reg == IOAPIC_REGISTER_TABLE + 6) {
            low = (int)i;
        } else if (fakes[0].writes[i].reg == IOAPIC_REGISTER_TABLE + 7) {
            high = (int)i;
        }
    }
    REQUIRE(low >= 0);
    CHECK(low < high);
    CHECK_EQUAL(fakes[0].entries[3], (uint64_t)APIC_LVT_MASKED);
}

TEST(ioApicMasksAPin) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[3] = entry(0x41, 1);
    ioApicMask(chip, 3, true);
    CHECK_EQUAL(fakes[0].entries[3], entry(0x41 | APIC_LVT_MASKED, 1));
}

TEST(ioApicReadsBackAfterMasking) {
    struct IoApic *chip = qemuChip();
    unsigned reads = fakes[0].reads;
    ioApicMask(chip, 3, true);
    CHECK_EQUAL(fakes[0].writeCount, 1u);
    // One read for the entry, one after the write.
    CHECK_EQUAL(fakes[0].reads - reads, 2u);
}

TEST(ioApicUnmasks) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[3] = entry(0x41 | APIC_LVT_MASKED, 1);
    ioApicMask(chip, 3, false);
    CHECK_EQUAL(fakes[0].entries[3], entry(0x41, 1));
}

// A level pin firmware left in service: made level if it was not, so the EOI register can end it.
TEST(ioApicClearsAStuckRemoteIrr) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[9] = 0x39 | APIC_LEVEL_TRIGGERED | IOAPIC_REMOTE_IRR;
    clearChip(chip);
    CHECK_EQUAL(fakes[0].eoiCount, 1u);
    CHECK_EQUAL(fakes[0].entries[9], (uint64_t)APIC_LVT_MASKED);
    CHECK(!hasLine("Unable to reset IRR"));
}

// The chip's first version has no EOI register: the trigger flipped to edge and back ends it.
TEST(ioApicClearsAnOldChipsRemoteIrr) {
    setReset(4);
    fakes[0].version = 0x11;
    registerChip(0, FAKE_ADDRESS, 0);
    fakes[0].entries[9] = 0x39 | APIC_LEVEL_TRIGGERED | IOAPIC_REMOTE_IRR;
    clearChip(&set.chips[0]);
    CHECK_EQUAL(fakes[0].eoiCount, 0u);
    CHECK_EQUAL(fakes[0].entries[9], (uint64_t)APIC_LVT_MASKED);
}

TEST(ioApicReportsAnIrrItCannotReset) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[9] = 0x39 | APIC_LEVEL_TRIGGERED | IOAPIC_REMOTE_IRR;
    fakes[0].irrStuck[9] = true;
    clearChip(chip);
    CHECK(hasLine("] Unable to reset IRR for apic: 0, pin :9\n"));
}

TEST(ioApicRoutesWithTheHighWordFirst) {
    struct IoApic *chip = qemuChip();
    const struct IoApicRoute route = {.vector = 0x20, .destination = 3, .level = true, .activeLow = true};
    ioApicSetRoute(chip, 4, &route);
    REQUIRE_EQUAL(fakes[0].writeCount, 2u);
    CHECK_EQUAL(fakes[0].writes[0].reg, IOAPIC_REGISTER_TABLE + 9);
    CHECK_EQUAL(fakes[0].writes[1].reg, IOAPIC_REGISTER_TABLE + 8);
    CHECK_EQUAL(fakes[0].entries[4],
                entry(0x20 | APIC_DELIVERY_FIXED | APIC_ACTIVE_LOW | APIC_LEVEL_TRIGGERED | APIC_LVT_MASKED, 3));
}

TEST(ioApicRoutesAnEdgeLine) {
    struct IoApic *chip = qemuChip();
    const struct IoApicRoute route = {.vector = 0x21};
    ioApicSetRoute(chip, 4, &route);
    CHECK_EQUAL(fakes[0].entries[4], entry(0x21 | APIC_LVT_MASKED, 0));
}

TEST(ioApicEndsALevelLineAtTheChip) {
    struct IoApic *chip = qemuChip();
    fakes[0].entries[9] = 0x39 | APIC_LEVEL_TRIGGERED | IOAPIC_REMOTE_IRR;
    ioApicEndLevel(chip, 9, 0x39);
    CHECK_EQUAL(fakes[0].eoiCount, 1u);
    CHECK_EQUAL(fakes[0].entries[9], (uint64_t)(0x39 | APIC_LEVEL_TRIGGERED));
}

TEST(ioApicEndsAnOldChipsLevelLineByItsTrigger) {
    setReset(4);
    fakes[0].version = 0x11;
    registerChip(0, FAKE_ADDRESS, 0);
    fakes[0].entries[9] = 0x39 | APIC_LEVEL_TRIGGERED | IOAPIC_REMOTE_IRR;
    fakes[0].writeCount = 0;
    ioApicEndLevel(&set.chips[0], 9, 0x39);
    CHECK_EQUAL(fakes[0].eoiCount, 0u);
    // Masked and edge, then the entry as it was: two words each, the low word second.
    REQUIRE_EQUAL(fakes[0].writeCount, 4u);
    CHECK_EQUAL(fakes[0].writes[1].value & (APIC_LVT_MASKED | APIC_LEVEL_TRIGGERED), APIC_LVT_MASKED);
    CHECK_EQUAL(fakes[0].entries[9], (uint64_t)(0x39 | APIC_LEVEL_TRIGGERED));
}

TEST(ioApicFindsAGsisChipAndPin) {
    setReset(4);
    fakes[1].pins = 32;
    registerChip(0, FAKE_ADDRESS, 0);
    registerChip(1, FAKE_ADDRESS + 0x1000, 24);
    unsigned pin = 0;
    CHECK(ioApicFind(&set, 4, &pin) == &set.chips[0]);
    CHECK_EQUAL(pin, 4u);
    CHECK(ioApicFind(&set, 30, &pin) == &set.chips[1]);
    CHECK_EQUAL(pin, 6u);
}

TEST(ioApicSaysWhenNoChipHoldsAGsi) {
    setReset(4);
    registerChip(0, FAKE_ADDRESS, 0);
    collectFromNow(&kernelLog, &console, &collected);
    unsigned pin = 0;
    CHECK(ioApicFind(&set, 99, &pin) == nullptr);
    logRemoveConsole(&kernelLog, &console);
    CHECK(hasLine("] ERROR: Unable to locate IOAPIC for GSI 99\n"));
}

// The MPS INTI flags: polarity 1 high, 3 low; trigger (bits 2-3) 1 edge, 3 level; 0 conforming.
static constexpr uint16_t HIGH = 1;
static constexpr uint16_t LOW = 3;
static constexpr uint16_t EDGE = 1 << 2;
static constexpr uint16_t LEVEL = 3 << 2;

static struct IoApicIsa isa;

static void buildIsa(const struct MadtOverride *overrides, size_t count, int sci) {
    collectFromNow(&kernelLog, &console, &collected);
    ioApicIsaBuild(&isa, overrides, count, sci);
    logRemoveConsole(&kernelLog, &console);
}

static void checkLine(const struct IoApicLine *line, uint32_t gsi, bool level, bool activeLow) {
    CHECK_EQUAL(line->gsi, gsi);
    CHECK_EQUAL(line->level, level);
    CHECK_EQUAL(line->activeLow, activeLow);
}

TEST(ioApicMapsEachIsaLineToItsOwnGsi) {
    buildIsa(nullptr, 0, IOAPIC_NO_SCI);
    for (unsigned irq = 0; irq < IOAPIC_ISA_LINES; irq++) {
        checkLine(&isa.lines[irq], irq, false, false);
    }
    CHECK(!isa.hasSci);
}

// QEMU q35's MADT (docs/research/APIC.md): IRQ 0 on GSI 2, the SCI on 9 level active high, 5, 10, 11 the same.
TEST(ioApicReadsQemusOverrides) {
    const struct MadtOverride overrides[] = {
        {.sourceIrq = 0, .gsi = 2},
        {.sourceIrq = 5, .gsi = 5, .flags = HIGH | LEVEL},
        {.sourceIrq = 9, .gsi = 9, .flags = HIGH | LEVEL},
        {.sourceIrq = 10, .gsi = 10, .flags = HIGH | LEVEL},
        {.sourceIrq = 11, .gsi = 11, .flags = HIGH | LEVEL},
    };
    buildIsa(overrides, 5, 9);
    checkLine(&isa.lines[0], 2, false, false);
    CHECK_EQUAL(isa.lines[2].gsi, IOAPIC_NO_GSI);
    checkLine(&isa.lines[4], 4, false, false);
    checkLine(&isa.lines[5], 5, true, false);
    checkLine(&isa.lines[9], 9, true, false);
    REQUIRE(isa.hasSci);
    checkLine(&isa.sci, 9, true, false);
}

TEST(ioApicMakesTheSciLevelActiveLowByDefault) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 9, .gsi = 9}};
    buildIsa(overrides, 1, 9);
    checkLine(&isa.sci, 9, true, true);
    checkLine(&isa.lines[9], 9, true, true);
}

TEST(ioApicMakesTheSciLevelActiveLowWithoutAnOverride) {
    buildIsa(nullptr, 0, 9);
    REQUIRE(isa.hasSci);
    checkLine(&isa.sci, 9, true, true);
    checkLine(&isa.lines[9], 9, true, true);
}

TEST(ioApicTakesAnSciAboveTheIsaLines) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 20, .gsi = 20, .flags = HIGH}};
    buildIsa(overrides, 1, 20);
    REQUIRE(isa.hasSci);
    checkLine(&isa.sci, 20, true, false);
    CHECK(!hasLine("Invalid bus_irq"));
}

TEST(ioApicMakesALevelTimerEdge) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 0, .gsi = 2, .flags = HIGH | LEVEL}};
    buildIsa(overrides, 1, IOAPIC_NO_SCI);
    checkLine(&isa.lines[0], 2, false, false);
}

TEST(ioApicRefusesAnOverrideFromAboveTheIsaLines) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 16, .gsi = 3}};
    buildIsa(overrides, 1, 9);
    CHECK(hasLine("] Invalid bus_irq 16 for legacy override\n"));
    checkLine(&isa.lines[3], 3, false, false);
}

TEST(ioApicTakesAnOverridesFlags) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 4, .gsi = 4, .flags = LOW | EDGE}};
    buildIsa(overrides, 1, IOAPIC_NO_SCI);
    checkLine(&isa.lines[4], 4, false, true);
}

TEST(ioApicWarnsOfTheReservedFlags) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 4, .gsi = 4, .flags = 2 | 2 << 2}};
    buildIsa(overrides, 1, IOAPIC_NO_SCI);
    CHECK(hasLine("] IOAPIC: Invalid polarity: 2, defaulting to low\n"));
    CHECK(hasLine("] IOAPIC: Invalid trigger mode 2 defaulting to level\n"));
    checkLine(&isa.lines[4], 4, true, true);
}

// A GSI moved to another line no longer belongs to its own ISA line, unless an override already moved that one.
TEST(ioApicSwapsTwoLines) {
    const struct MadtOverride overrides[] = {{.sourceIrq = 3, .gsi = 4}, {.sourceIrq = 4, .gsi = 3}};
    buildIsa(overrides, 2, IOAPIC_NO_SCI);
    CHECK_EQUAL(isa.lines[3].gsi, 4u);
    CHECK_EQUAL(isa.lines[4].gsi, 3u);
}
