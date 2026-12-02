#include "irq/apic.h"
#include "irq/vectors.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <string.h>

// The address firmware leaves the xAPIC page at, with the boot core's flag.
static constexpr uint64_t FIRMWARE_BASE = 0xfee00000 | APIC_BASE_BSP;
static constexpr uint64_t XAPIC_ON = FIRMWARE_BASE | APIC_BASE_ENABLE;
static constexpr uint64_t X2APIC_ON = XAPIC_ON | APIC_BASE_X2APIC;

TEST(apicStaysXapicWithoutX2apic) {
    struct ApicFacts facts = {.base = XAPIC_ON};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(!choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_NO_X2APIC);
    CHECK_EQUAL(choice.writeCount, 0u);
}

TEST(apicEnablesAnApicFirmwareLeftOff) {
    struct ApicFacts facts = {.base = FIRMWARE_BASE};
    struct ApicChoice choice = apicChoose(&facts);
    REQUIRE_EQUAL(choice.writeCount, 1u);
    CHECK_EQUAL(choice.writes[0], XAPIC_ON);
}

TEST(apicTurnsX2apicOnFromXapic) {
    struct ApicFacts facts = {.hasX2apic = true, .base = XAPIC_ON};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_ENABLED);
    REQUIRE_EQUAL(choice.writeCount, 1u);
    CHECK_EQUAL(choice.writes[0], X2APIC_ON);
}

// Disabled straight to x2APIC faults (SDM; QEMU's apic_set_base_check): xAPIC first.
TEST(apicGoesThroughXapicFromDisabled) {
    struct ApicFacts facts = {.hasX2apic = true, .base = FIRMWARE_BASE};
    struct ApicChoice choice = apicChoose(&facts);
    REQUIRE_EQUAL(choice.writeCount, 2u);
    CHECK_EQUAL(choice.writes[0], XAPIC_ON);
    CHECK_EQUAL(choice.writes[1], X2APIC_ON);
}

TEST(apicKeepsFirmwaresX2apic) {
    struct ApicFacts facts = {.hasX2apic = true, .base = X2APIC_ON};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_BY_FIRMWARE);
    CHECK_EQUAL(choice.writeCount, 0u);
}

TEST(apicHonoursTheDmarOptOut) {
    struct ApicFacts facts = {.hasX2apic = true, .base = XAPIC_ON, .optOut = true};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(!choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_OPT_OUT);
    CHECK_EQUAL(choice.writeCount, 0u);
}

// FreeBSD's madt_setup_local: an opt-out does not undo what firmware itself turned on.
TEST(apicKeepsFirmwaresX2apicDespiteTheOptOut) {
    struct ApicFacts facts = {.hasX2apic = true, .base = X2APIC_ON, .optOut = true};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_BY_FIRMWARE);
}

TEST(apicStaysXapicWhenTheSettingSays) {
    struct ApicFacts facts = {.hasX2apic = true, .base = XAPIC_ON, .noX2apic = true};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(!choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_SETTING);
    CHECK_EQUAL(choice.writeCount, 0u);
}

// Linux's __x2apic_disable: x2APIC to xAPIC directly faults, so through disabled.
TEST(apicTurnsFirmwaresX2apicOffThroughDisabled) {
    struct ApicFacts facts = {.hasX2apic = true, .base = X2APIC_ON, .noX2apic = true, .x2apicId = 254};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(!choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_TURNED_OFF);
    REQUIRE_EQUAL(choice.writeCount, 2u);
    CHECK_EQUAL(choice.writes[0], FIRMWARE_BASE);
    CHECK_EQUAL(choice.writes[1], XAPIC_ON);
}

// Linux's setup_nox2apic: an ID of 255 or more cannot be named in xAPIC mode, checked before the lock.
TEST(apicKeepsX2apicForABigId) {
    struct ApicFacts facts = {.hasX2apic = true, .base = X2APIC_ON, .noX2apic = true, .locked = true, .x2apicId = 255};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_ID_TOO_BIG);
    CHECK_EQUAL(choice.writeCount, 0u);
}

TEST(apicKeepsALockedX2apic) {
    struct ApicFacts facts = {.hasX2apic = true, .base = X2APIC_ON, .noX2apic = true, .locked = true};
    struct ApicChoice choice = apicChoose(&facts);
    CHECK(choice.x2apic);
    CHECK_EQUAL(choice.reason, APIC_REASON_LOCKED);
    CHECK_EQUAL(choice.writeCount, 0u);
}

static struct Collected logged;
static struct LogConsole console;

static void logChoice(const struct ApicFacts *facts) {
    logged = (struct Collected){0};
    struct ApicChoice choice = apicChoose(facts);
    collectFromNow(&kernelLog, &console, &logged);
    apicChoiceLog(&kernelLog, &choice, facts);
    logRemoveConsole(&kernelLog, &console);
}

static bool hasLine(const char *line) {
    return strstr(logged.text, line) != nullptr;
}

TEST(apicLogsItsChoiceAsLinux) {
    logChoice(&(struct ApicFacts){.hasX2apic = true, .base = XAPIC_ON});
    CHECK(hasLine("] x2apic enabled\n"));
    CHECK(hasLine("] APIC: Switched APIC routing to: physical x2apic\n"));
    logChoice(&(struct ApicFacts){.hasX2apic = true, .base = X2APIC_ON});
    CHECK(hasLine("] x2apic: enabled by BIOS, switching to x2apic ops\n"));
    logChoice(&(struct ApicFacts){.hasX2apic = true, .base = XAPIC_ON, .optOut = true});
    CHECK(hasLine("] x2apic is disabled because BIOS sets x2apic opt out bit.\n"));
    CHECK(hasLine("] APIC: Switched APIC routing to: physical flat\n"));
    logChoice(&(struct ApicFacts){.hasX2apic = true, .base = X2APIC_ON, .noX2apic = true});
    CHECK(hasLine("] x2apic already enabled.\n"));
    CHECK(hasLine("] x2apic disabled\n"));
    logChoice(&(struct ApicFacts){.hasX2apic = true, .base = X2APIC_ON, .noX2apic = true, .locked = true});
    CHECK(hasLine("] APIC locked in x2apic mode, can't disable\n"));
    logChoice(&(struct ApicFacts){.hasX2apic = true, .base = X2APIC_ON, .noX2apic = true, .x2apicId = 0x1234});
    CHECK(hasLine("] Apicid: 00001234, cannot enforce nox2apic\n"));
}

TEST(apicSaysNothingWithoutX2apic) {
    logChoice(&(struct ApicFacts){.base = XAPIC_ON});
    CHECK(!hasLine("x2apic"));
    CHECK(hasLine("] APIC: Switched APIC routing to: physical flat\n"));
}

static constexpr uint32_t EXTINT_MASKED = APIC_DELIVERY_EXTINT | APIC_LVT_MASKED;
static constexpr uint32_t NMI_MASKED = APIC_DELIVERY_NMI | APIC_LVT_MASKED;

TEST(apicWiresLinuxsPinsWithoutMadtEntries) {
    struct ApicLint lint = apicLint(nullptr, 0, 0, true);
    CHECK_EQUAL(lint.lint0, EXTINT_MASKED);
    CHECK_EQUAL(lint.lint1, APIC_DELIVERY_NMI);
    lint = apicLint(nullptr, 0, 0, false);
    CHECK_EQUAL(lint.lint1, NMI_MASKED);
}

// QEMU's MADT: LINT1 for every CPU, conforming flags.
TEST(apicTakesTheNmiPinFromTheMadt) {
    struct MadtLocalNmi nmis[] = {{.acpiId = MADT_ALL_CPUS, .flags = 0, .lint = 1}};
    struct ApicLint lint = apicLint(nmis, 1, 0, true);
    CHECK_EQUAL(lint.lint0, EXTINT_MASKED);
    CHECK_EQUAL(lint.lint1, APIC_DELIVERY_NMI);
}

// Active low (polarity 3) on LINT0; a level trigger (3 << 2) is ignored, as NMI is edge; LINT1 then unused.
TEST(apicFollowsTheMadtsPinAndPolarity) {
    struct MadtLocalNmi nmis[] = {{.acpiId = 2, .flags = 0xf, .lint = 0}};
    struct ApicLint lint = apicLint(nmis, 1, 2, true);
    CHECK_EQUAL(lint.lint0, APIC_DELIVERY_NMI | APIC_ACTIVE_LOW);
    CHECK_EQUAL(lint.lint1, NMI_MASKED);
}

TEST(apicIgnoresAnotherCoresNmiEntry) {
    struct MadtLocalNmi nmis[] = {{.acpiId = 3, .flags = 0, .lint = 1}};
    struct ApicLint lint = apicLint(nmis, 1, 2, true);
    CHECK_EQUAL(lint.lint0, EXTINT_MASKED);
    CHECK_EQUAL(lint.lint1, NMI_MASKED);
}

TEST(apicKeepsTheExternalNmiOnTheBootCore) {
    struct MadtLocalNmi nmis[] = {{.acpiId = MADT_ALL_CPUS, .flags = 0, .lint = 1}};
    struct ApicLint lint = apicLint(nmis, 1, 0, false);
    CHECK_EQUAL(lint.lint1, NMI_MASKED);
}

// A fake APIC: registers by offset, the ISR, IRR and ESR modelled, every write recorded in order.
static constexpr size_t FAKE_WRITES_MOST = 64;

struct FakeApic {
    uint32_t registers[0x400 / 16];
    uint32_t isr[APIC_VECTOR_WORDS];
    uint32_t irr[APIC_VECTOR_WORDS];
    // In-service bits an EOI cannot clear.
    uint32_t stuckIsr[APIC_VECTOR_WORDS];
    // Errors the ESR latches at its next write.
    uint32_t errors;
    struct {
        enum ApicRegister reg;
        uint32_t value;
    } writes[FAKE_WRITES_MOST];
    size_t writeCount;
    unsigned eoiCount;
    uint32_t ipiDestination;
    uint32_t ipiCommand;
};

static uint32_t fakeRead(void *context, enum ApicRegister reg) {
    struct FakeApic *fake = context;
    if (reg >= APIC_ISR && reg < APIC_ISR + 0x80) {
        return fake->isr[(reg - APIC_ISR) / 16];
    }
    if (reg >= APIC_IRR && reg < APIC_IRR + 0x80) {
        return fake->irr[(reg - APIC_IRR) / 16];
    }
    return fake->registers[reg / 16];
}

// The SDM's EOI: the highest vector in service ends.
static void fakeEoi(struct FakeApic *fake) {
    fake->eoiCount++;
    for (int word = APIC_VECTOR_WORDS - 1; word >= 0; word--) {
        if (fake->isr[word] != 0) {
            uint32_t highest = 1u << (31 - __builtin_clz(fake->isr[word]));
            fake->isr[word] &= ~highest | fake->stuckIsr[word];
            return;
        }
    }
}

static void fakeWrite(void *context, enum ApicRegister reg, uint32_t value) {
    struct FakeApic *fake = context;
    if (fake->writeCount < FAKE_WRITES_MOST) {
        fake->writes[fake->writeCount].reg = reg;
        fake->writes[fake->writeCount].value = value;
        fake->writeCount++;
    }
    if (reg == APIC_EOI) {
        fakeEoi(fake);
    } else if (reg == APIC_ESR) {
        fake->registers[APIC_ESR / 16] = fake->errors;
        fake->errors = 0;
    } else {
        fake->registers[reg / 16] = value;
    }
}

static void fakeSendIpi(void *context, uint32_t destination, uint32_t command) {
    struct FakeApic *fake = context;
    fake->ipiDestination = destination;
    fake->ipiCommand = command;
}

static uint32_t fakeId(void *context) {
    struct FakeApic *fake = context;
    return fake->registers[APIC_ID / 16];
}

static const struct ApicOps FAKE_OPS = {
    .read = fakeRead, .write = fakeWrite, .sendIpi = fakeSendIpi, .id = fakeId, .routing = "fake"};

static struct FakeApic fake;
static const struct Apic FAKE_APIC = {.ops = &FAKE_OPS, .context = &fake};

// An APIC as firmware might leave it: enabled, six LVTs past the first (a Kaby Lake's 0x00060015, Linux's maxlvt 6).
static void fakeReset(uint32_t version) {
    fake = (struct FakeApic){0};
    fake.registers[APIC_VERSION / 16] = version;
    fake.registers[APIC_SVR / 16] = 0x1ff;
    fake.registers[APIC_TPR / 16] = 0x20;
}

// The index of reg's first write from start, or -1.
static int writeIndex(enum ApicRegister reg, size_t start) {
    for (size_t i = start; i < fake.writeCount; i++) {
        if (fake.writes[i].reg == reg) {
            return (int)i;
        }
    }
    return -1;
}

static const struct ApicLint QEMU_LINT = {.lint0 = EXTINT_MASKED, .lint1 = APIC_DELIVERY_NMI};

TEST(apicIsSoftwareDisabledFirst) {
    fakeReset(0x00060015);
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    REQUIRE(fake.writeCount > 0);
    CHECK_EQUAL(fake.writes[0].reg, APIC_SVR);
    CHECK_EQUAL(fake.writes[0].value, 0xffu);
}

TEST(apicEndsEnabledWithTheSpuriousVector) {
    fakeReset(0x00060015);
    fake.registers[APIC_SVR / 16] = APIC_SVR_SUPPRESS_EOI_BROADCAST | 0x0f;
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK_EQUAL(fake.registers[APIC_SVR / 16], APIC_SVR_ENABLE | 0xffu);
}

TEST(apicTakesEveryVectorFromThirtyTwo) {
    fakeReset(0x00060015);
    fake.registers[APIC_TPR / 16] = 0xffffff20;
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK_EQUAL(fake.registers[APIC_TPR / 16], 0xffffff10u);
}

TEST(apicMasksEveryLvtButThePinsAndErrors) {
    fakeReset(0x00060015);
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK_EQUAL(fake.registers[APIC_LVT_TIMER / 16], APIC_LVT_MASKED);
    CHECK_EQUAL(fake.registers[APIC_LVT_THERMAL / 16], APIC_LVT_MASKED);
    CHECK_EQUAL(fake.registers[APIC_LVT_PMC / 16], APIC_LVT_MASKED);
    CHECK_EQUAL(fake.registers[APIC_LVT_CMCI / 16], APIC_LVT_MASKED);
    CHECK_EQUAL(fake.registers[APIC_LVT_LINT0 / 16], EXTINT_MASKED);
    CHECK_EQUAL(fake.registers[APIC_LVT_LINT1 / 16], APIC_DELIVERY_NMI);
    CHECK_EQUAL(fake.registers[APIC_LVT_ERROR / 16], 0xfeu);
}

// An APIC with three LVTs past the first has no PMC, thermal or CMCI entry, and no ESR to clear (Pentium erratum 3AP).
TEST(apicLeavesAbsentLvtsAlone) {
    fakeReset(0x00030010);
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK_EQUAL(writeIndex(APIC_LVT_PMC, 0), -1);
    CHECK_EQUAL(writeIndex(APIC_LVT_THERMAL, 0), -1);
    CHECK_EQUAL(writeIndex(APIC_LVT_CMCI, 0), -1);
    CHECK_EQUAL(writeIndex(APIC_ESR, 0), -1);
    CHECK_EQUAL(fake.registers[APIC_LVT_ERROR / 16], 0xfeu);
}

// Linux's lapic_setup_esr: cleared, the error vector set, cleared again, as the SDM says.
TEST(apicClearsTheEsrAroundTheErrorVector) {
    fakeReset(0x00060015);
    fake.errors = 0x40;
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    int first = writeIndex(APIC_ESR, 0);
    int vector = -1;
    for (size_t i = 0; i < fake.writeCount && vector < 0; i++) {
        vector = fake.writes[i].reg == APIC_LVT_ERROR && fake.writes[i].value == VECTOR_ERROR ? (int)i : -1;
    }
    REQUIRE(first >= 0 && vector >= 0);
    int second = writeIndex(APIC_ESR, (size_t)first + 1);
    CHECK(first < vector);
    CHECK(vector < second);
    CHECK_EQUAL(fake.writes[first].value, 0u);
    CHECK_EQUAL(fake.writes[second].value, 0u);
    CHECK_EQUAL(fake.registers[APIC_ESR / 16], 0u);
}

TEST(apicEndsStaleInterruptsBeforeEnabling) {
    fakeReset(0x00060015);
    fake.isr[1] = 1u << 3;
    fake.isr[7] = 1u << 31;
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK_EQUAL(fake.eoiCount, 2u);
    CHECK_EQUAL(fake.isr[1], 0u);
    CHECK_EQUAL(fake.isr[7], 0u);
    CHECK(!report.isrStale);
    int lastEoi = -1;
    for (size_t i = 0; i < fake.writeCount; i++) {
        lastEoi = fake.writes[i].reg == APIC_EOI ? (int)i : lastEoi;
    }
    int enable = writeIndex(APIC_SVR, 1);
    CHECK(lastEoi < enable);
}

TEST(apicReportsAnIsrItCannotClear) {
    fakeReset(0x00060015);
    fake.isr[2] = 1u << 5;
    fake.stuckIsr[2] = 1u << 5;
    fake.irr[6] = 1u << 1;
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK(report.isrStale);
    CHECK_EQUAL(report.staleIsr[2], 1u << 5);
    CHECK(report.irrStale);
    CHECK_EQUAL(report.staleIrr[6], 1u << 1);
}

TEST(apicReportsNothingStaleOnACleanApic) {
    fakeReset(0x00060015);
    struct ApicCoreReport report;
    apicSetUpCore(&FAKE_APIC, QEMU_LINT, &report);
    CHECK(!report.isrStale);
    CHECK(!report.irrStale);
    CHECK_EQUAL(fake.eoiCount, 0u);
}

TEST(apicEndsAnUnexpectedVectorOnlyWhenInService) {
    fakeReset(0x00060015);
    fake.isr[0x41 / 32] = 1u << (0x41 % 32);
    CHECK(apicAckUnexpected(&FAKE_APIC, 0x41));
    CHECK_EQUAL(fake.eoiCount, 1u);
    CHECK(!apicAckUnexpected(&FAKE_APIC, 0x42));
    CHECK_EQUAL(fake.eoiCount, 1u);
}

TEST(apicWritesBitmapsAsLinux) {
    uint32_t words[APIC_VECTOR_WORDS] = {[0] = 1, [7] = 0x80000000};
    char text[APIC_BITMAP_TEXT_SIZE];
    apicBitmapText(words, text);
    CHECK_EQUAL(text, "80000000,00000000,00000000,00000000,00000000,00000000,00000000,00000001");
}

TEST(apicNamesErrorsAsLinux) {
    char text[256];
    apicErrorText(0x41, text, sizeof(text));
    CHECK_EQUAL(text, " : Send CS error : Received illegal vector");
    apicErrorText(0x80, text, sizeof(text));
    CHECK_EQUAL(text, " : Illegal register address");
    apicErrorText(0x100, text, sizeof(text));
    CHECK_EQUAL(text, "");
}

TEST(apicErrorNamesStopAtTheBuffersEnd) {
    char text[12];
    apicErrorText(0xff, text, sizeof(text));
    CHECK_EQUAL(strlen(text), sizeof(text) - 1);
}

// The xAPIC's ops on a page in RAM: registers at their offsets, the ICR's destination in its high word's top byte.
TEST(apicXapicOpsUseThePage) {
    static uint32_t page[1024];
    memset(page, 0, sizeof(page));
    page[APIC_ID / 4] = 0x05000000;
    page[APIC_VERSION / 4] = 0x00050014;
    CHECK_EQUAL(apicXapicOps.read(page, APIC_VERSION), 0x00050014u);
    apicXapicOps.write(page, APIC_TPR, 0x10);
    CHECK_EQUAL(page[APIC_TPR / 4], 0x10u);
    CHECK_EQUAL(apicXapicOps.id(page), 5u);
    apicXapicOps.sendIpi(page, 3, APIC_DELIVERY_NMI);
    CHECK_EQUAL(page[APIC_ICR_HIGH / 4], 3u << 24);
    CHECK_EQUAL(page[APIC_ICR_LOW / 4], APIC_DELIVERY_NMI);
    CHECK_EQUAL(apicXapicOps.routing, "physical flat");
}

// With a shorthand the destination is not written, as Linux's __default_send_IPI_shortcut: a self-IPI from an NMI
// then leaves alone the destination an interrupted sender wrote and has yet to send to.
TEST(apicXapicShorthandLeavesTheDestination) {
    static uint32_t page[1024];
    memset(page, 0, sizeof(page));
    page[APIC_ICR_HIGH / 4] = 7u << 24;
    apicXapicOps.sendIpi(page, 3, APIC_ICR_SELF | 0xf6);
    CHECK_EQUAL(page[APIC_ICR_HIGH / 4], 7u << 24);
    CHECK_EQUAL(page[APIC_ICR_LOW / 4], APIC_ICR_SELF | 0xf6u);
    CHECK_EQUAL(apicX2apicOps.routing, "physical x2apic");
}

// One-shot: the divider at 1 before the LVT entry, which is on VECTOR_LOCAL_TIMER, unmasked, in mode 0; nothing armed.
TEST(apicTimerOneShotDividesByOne) {
    fakeReset(0x00060015);
    apicTimerSetUp(&FAKE_APIC, APIC_TIMER_ONE_SHOT, false);
    REQUIRE_EQUAL(fake.writeCount, 2u);
    CHECK_EQUAL(fake.writes[0].reg, APIC_TIMER_DIVIDE);
    CHECK_EQUAL(fake.writes[0].value, 0xbu);
    CHECK_EQUAL(fake.writes[1].reg, APIC_LVT_TIMER);
    CHECK_EQUAL(fake.writes[1].value, (uint32_t)VECTOR_LOCAL_TIMER);
    CHECK_EQUAL(fake.registers[APIC_TIMER_INITIAL / 16], 0u);
}

// The TSC deadline: mode 2 in bits 17-18 (Linux's 0x40000 | vector), and no divider, which the mode ignores.
TEST(apicTimerTscDeadlineSetsItsMode) {
    fakeReset(0x00060015);
    apicTimerSetUp(&FAKE_APIC, APIC_TIMER_TSC_DEADLINE, false);
    REQUIRE_EQUAL(fake.writeCount, 1u);
    CHECK_EQUAL(fake.writes[0].reg, APIC_LVT_TIMER);
    CHECK_EQUAL(fake.writes[0].value, 0x40000u | VECTOR_LOCAL_TIMER);
}

// Masked while its rate is measured: it counts, but raises nothing.
TEST(apicTimerCanBeSetUpMasked) {
    fakeReset(0x00060015);
    apicTimerSetUp(&FAKE_APIC, APIC_TIMER_ONE_SHOT, true);
    CHECK_EQUAL(fake.registers[APIC_LVT_TIMER / 16], 0x10000u | VECTOR_LOCAL_TIMER);
}

// Every IPI sent, in order: an INIT is two.
static struct {
    uint32_t destination[4];
    uint32_t command[4];
    unsigned count;
} sent;

static void recordIpi(void *, uint32_t destination, uint32_t command) {
    if (sent.count < 4) {
        sent.destination[sent.count] = destination;
        sent.command[sent.count] = command;
    }
    sent.count++;
}

// Linux's send_init_sequence: INIT asserted, level-triggered, then deasserted, to the core's APIC ID; the core is
// then in wait-for-SIPI, as one never started.
TEST(apicSendsInitAssertedThenDeasserted) {
    sent = (typeof(sent)){};
    const struct ApicOps ops = {.sendIpi = recordIpi, .routing = "recording"};
    const struct Apic apic = {.ops = &ops};
    apicSendInit(&apic, 3);
    REQUIRE_EQUAL(sent.count, 2u);
    CHECK_EQUAL(sent.destination[0], 3u);
    CHECK_EQUAL(sent.command[0], APIC_LEVEL_TRIGGERED | APIC_ICR_ASSERT | APIC_DELIVERY_INIT);
    CHECK_EQUAL(sent.destination[1], 3u);
    CHECK_EQUAL(sent.command[1], APIC_LEVEL_TRIGGERED | APIC_DELIVERY_INIT);
}
