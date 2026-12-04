#include "irq/apic.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "irq/vectors.h"
#include "lib/errno.h"
#include "lib/format.h"
#include "log/log.h"
#include "log/panic.h"

// The x2APIC's registers are MSRs. The ICR's write is not serializing, so an IPI could pass the stores it announces:
// mfence and lfence first, as Linux's weak_wrmsr_fence and FreeBSD's lapic_write32. Linux drops them on AMD, which
// does not need them; kept everywhere until a measurement says they cost (CLAUDE.md rule 13).
static uint32_t x2apicReadOp(void *, enum ApicRegister reg) {
    return x2apicRead(reg);
}

static void x2apicWriteOp(void *, enum ApicRegister reg, uint32_t value) {
    x2apicWrite(reg, value);
}

static void x2apicSendIpi(void *, uint32_t destination, uint32_t command) {
    __asm__ volatile("mfence; lfence" : : : "memory");
    x2apicWrite(APIC_ICR_LOW, (uint64_t)destination << 32 | command);
}

static uint32_t x2apicId(void *) {
    return x2apicRead(APIC_ID);
}

const struct ApicOps apicX2apicOps = {
    .read = x2apicReadOp,
    .write = x2apicWriteOp,
    .sendIpi = x2apicSendIpi,
    .id = x2apicId,
    .routing = "physical x2apic",
};

static volatile uint32_t *xapicRegister(void *page, enum ApicRegister reg) {
    return (volatile uint32_t *)((char *)page + reg);
}

static uint32_t xapicReadOp(void *page, enum ApicRegister reg) {
    return *xapicRegister(page, reg);
}

static void xapicWriteOp(void *page, enum ApicRegister reg, uint32_t value) {
    *xapicRegister(page, reg) = value;
}

static void xapicWaitIdle(void *page) {
    while ((*xapicRegister(page, APIC_ICR_LOW) & APIC_DELIVERY_PENDING) != 0) {
        cpuRelax();
    }
}

// Linux's __default_send_IPI_dest_field and _shortcut: the last IPI sent first, then the destination unless a
// shorthand names it, as writing the low word sends.
static void xapicSendIpi(void *page, uint32_t destination, uint32_t command) {
    xapicWaitIdle(page);
    if ((command & APIC_ICR_SHORTHAND) == 0) {
        *xapicRegister(page, APIC_ICR_HIGH) = destination << 24;
    }
    *xapicRegister(page, APIC_ICR_LOW) = command;
}

static uint32_t xapicId(void *page) {
    return *xapicRegister(page, APIC_ID) >> 24;
}

const struct ApicOps apicXapicOps = {
    .read = xapicReadOp,
    .write = xapicWriteOp,
    .sendIpi = xapicSendIpi,
    .id = xapicId,
    .routing = "physical flat",
};

static void addWrite(struct ApicChoice *choice, uint64_t base) {
    choice->writes[choice->writeCount++] = base;
}

// From x2APIC to xAPIC through disabled (Linux's __x2apic_disable).
static struct ApicChoice turnX2apicOff(uint64_t base) {
    struct ApicChoice choice = {.reason = APIC_REASON_TURNED_OFF};
    addWrite(&choice, base & ~(APIC_BASE_ENABLE | APIC_BASE_X2APIC));
    addWrite(&choice, (base & ~APIC_BASE_X2APIC) | APIC_BASE_ENABLE);
    return choice;
}

// Firmware left x2APIC on: kept, unless nox2apic and Linux's setup_nox2apic lets it go.
static struct ApicChoice chooseFromX2apic(const struct ApicFacts *facts) {
    struct ApicChoice keep = {.x2apic = true, .reason = APIC_REASON_BY_FIRMWARE};
    if (!facts->noX2apic) {
        return keep;
    }
    if (facts->x2apicId >= 255) {
        keep.reason = APIC_REASON_ID_TOO_BIG;
        return keep;
    }
    if (facts->locked) {
        keep.reason = APIC_REASON_LOCKED;
        return keep;
    }
    return turnX2apicOff(facts->base);
}

struct ApicChoice apicChoose(const struct ApicFacts *facts) {
    uint64_t base = facts->base;
    if ((base & APIC_BASE_X2APIC) != 0 && (base & APIC_BASE_ENABLE) != 0) {
        return chooseFromX2apic(facts);
    }
    struct ApicChoice choice = {.reason = APIC_REASON_NO_X2APIC};
    // Disabled to x2APIC faults: enabled as xAPIC first.
    base &= ~APIC_BASE_X2APIC;
    if ((base & APIC_BASE_ENABLE) == 0) {
        base |= APIC_BASE_ENABLE;
        addWrite(&choice, base);
    }
    if (!facts->hasX2apic) {
        return choice;
    }
    if (facts->noX2apic) {
        choice.reason = APIC_REASON_SETTING;
        return choice;
    }
    if (facts->optOut) {
        choice.reason = APIC_REASON_OPT_OUT;
        return choice;
    }
    choice.x2apic = true;
    choice.reason = APIC_REASON_ENABLED;
    addWrite(&choice, base | APIC_BASE_X2APIC);
    return choice;
}

void apicChoiceLog(struct Log *log, const struct ApicChoice *choice, const struct ApicFacts *facts) {
    switch (choice->reason) {
    case APIC_REASON_ENABLED:
        logWriteTo(log, LOG_INFO, "x2apic enabled");
        break;
    case APIC_REASON_BY_FIRMWARE:
        logWriteTo(log, LOG_INFO, "x2apic: enabled by BIOS, switching to x2apic ops");
        break;
    case APIC_REASON_OPT_OUT:
        logWriteTo(log, LOG_WARNING, "x2apic is disabled because BIOS sets x2apic opt out bit.");
        break;
    case APIC_REASON_TURNED_OFF:
        logWriteTo(log, LOG_WARNING, "x2apic already enabled.");
        logWriteTo(log, LOG_INFO, "x2apic disabled");
        break;
    case APIC_REASON_LOCKED:
        logWriteTo(log, LOG_INFO, "x2apic: enabled by BIOS, switching to x2apic ops");
        logWriteTo(log, LOG_WARNING, "APIC locked in x2apic mode, can't disable");
        break;
    case APIC_REASON_ID_TOO_BIG:
        logWriteTo(log, LOG_INFO, "x2apic: enabled by BIOS, switching to x2apic ops");
        logWriteTo(log, LOG_WARNING, "Apicid: %08x, cannot enforce nox2apic", facts->x2apicId);
        break;
    case APIC_REASON_NO_X2APIC:
    case APIC_REASON_SETTING:
        break;
    }
    const char *routing = choice->x2apic ? apicX2apicOps.routing : apicXapicOps.routing;
    logWriteTo(log, LOG_INFO, "APIC: Switched APIC routing to: %s", routing);
}

static constexpr uint16_t POLARITY_ACTIVE_LOW = 3;

static bool namesCore(const struct MadtLocalNmi *nmi, uint32_t acpiId) {
    return nmi->acpiId == MADT_ALL_CPUS || nmi->acpiId == acpiId;
}

struct ApicLint apicLint(const struct MadtLocalNmi *nmis, size_t count, uint32_t acpiId, bool bootCore) {
    struct ApicLint lint = {
        .lint0 = APIC_DELIVERY_EXTINT | APIC_LVT_MASKED,
        .lint1 = APIC_DELIVERY_NMI | APIC_LVT_MASKED,
    };
    if (!bootCore) {
        return lint;
    }
    if (count == 0) {
        lint.lint1 = APIC_DELIVERY_NMI;
        return lint;
    }
    for (size_t i = 0; i < count; i++) {
        if (!namesCore(&nmis[i], acpiId) || nmis[i].lint > 1) {
            continue;
        }
        uint32_t entry = APIC_DELIVERY_NMI;
        if ((nmis[i].flags & MADT_POLARITY_MASK) == POLARITY_ACTIVE_LOW) {
            entry |= APIC_ACTIVE_LOW;
        }
        *(nmis[i].lint == 0 ? &lint.lint0 : &lint.lint1) = entry;
    }
    return lint;
}

uint32_t apicRead(const struct Apic *apic, enum ApicRegister reg) {
    return apic->ops->read(apic->context, reg);
}

void apicWrite(const struct Apic *apic, enum ApicRegister reg, uint32_t value) {
    apic->ops->write(apic->context, reg, value);
}

static void readVectors(const struct Apic *apic, enum ApicRegister first, uint32_t words[APIC_VECTOR_WORDS]) {
    for (unsigned i = 0; i < APIC_VECTOR_WORDS; i++) {
        words[i] = apicRead(apic, first + i * 16);
    }
}

static bool anySet(const uint32_t words[APIC_VECTOR_WORDS]) {
    for (unsigned i = 0; i < APIC_VECTOR_WORDS; i++) {
        if (words[i] != 0) {
            return true;
        }
    }
    return false;
}

// Linux's __setup_APIC_LVTT, divide by 1 where Linux divides by 16 (Haiku's choice): a count is one APIC clock, the
// finest the timer can wait, and 2^31 of them still cover two seconds at 1 GHz. The mfence after the LVT orders it
// before the deadline MSR's write, which is not serializing (Linux: "According to Intel, MFENCE can do the
// serialization here").
void apicTimerSetUp(const struct Apic *apic, enum ApicTimerMode mode, bool masked) {
    uint32_t lvt = VECTOR_LOCAL_TIMER | (masked ? APIC_LVT_MASKED : 0);
    if (mode == APIC_TIMER_TSC_DEADLINE) {
        apicWrite(apic, APIC_LVT_TIMER, lvt | APIC_LVT_TIMER_TSC_DEADLINE);
        __asm__ volatile("mfence" : : : "memory");
        return;
    }
    apicWrite(apic, APIC_TIMER_DIVIDE, APIC_TIMER_DIVIDE_1);
    apicWrite(apic, APIC_LVT_TIMER, lvt);
}

// Linux's apic_clear_isr: an EOI for each vector in service, as a higher one may have preempted a lower; what stays is
// reported, then what waits in the IRR.
static void clearStale(const struct Apic *apic, struct ApicCoreReport *report) {
    uint32_t isr[APIC_VECTOR_WORDS];
    readVectors(apic, APIC_ISR, isr);
    for (unsigned i = 0; i < APIC_VECTOR_WORDS; i++) {
        for (int bits = __builtin_popcount(isr[i]); bits > 0; bits--) {
            apicWrite(apic, APIC_EOI, 0);
        }
    }
    readVectors(apic, APIC_ISR, report->staleIsr);
    report->isrStale = anySet(report->staleIsr);
    readVectors(apic, APIC_IRR, report->staleIrr);
    report->irrStale = anySet(report->staleIrr);
}

static void maskLvts(const struct Apic *apic, unsigned maxLvt) {
    apicWrite(apic, APIC_LVT_TIMER, APIC_LVT_MASKED);
    apicWrite(apic, APIC_LVT_LINT0, APIC_LVT_MASKED);
    apicWrite(apic, APIC_LVT_LINT1, APIC_LVT_MASKED);
    apicWrite(apic, APIC_LVT_ERROR, APIC_LVT_MASKED);
    if (maxLvt >= 4) {
        apicWrite(apic, APIC_LVT_PMC, APIC_LVT_MASKED);
    }
    if (maxLvt >= 5) {
        apicWrite(apic, APIC_LVT_THERMAL, APIC_LVT_MASKED);
    }
    if (maxLvt >= 6) {
        apicWrite(apic, APIC_LVT_CMCI, APIC_LVT_MASKED);
    }
}

void apicSetUpCore(const struct Apic *apic, struct ApicLint lint, struct ApicCoreReport *report) {
    unsigned maxLvt = apicMaxLvt(apicRead(apic, APIC_VERSION));
    apicWrite(apic, APIC_SVR, apicRead(apic, APIC_SVR) & ~APIC_SVR_ENABLE);
    maskLvts(apic, maxLvt);
    apicWrite(apic, APIC_TPR, (apicRead(apic, APIC_TPR) & ~0xffu) | APIC_TPR_ACCEPT_ALL);
    clearStale(apic, report);
    uint32_t svr = apicRead(apic, APIC_SVR) & ~(APIC_VECTOR_MASK | APIC_SVR_SUPPRESS_EOI_BROADCAST);
    apicWrite(apic, APIC_SVR, svr | APIC_SVR_ENABLE | VECTOR_SPURIOUS);
    apicWrite(apic, APIC_LVT_LINT0, lint.lint0);
    apicWrite(apic, APIC_LVT_LINT1, lint.lint1);
    // Before the vector too: Pentium erratum 3AP, as Linux's lapic_setup_esr. Absent below four LVTs.
    if (maxLvt > 3) {
        apicWrite(apic, APIC_ESR, 0);
    }
    apicWrite(apic, APIC_LVT_ERROR, VECTOR_ERROR);
    if (maxLvt > 3) {
        apicWrite(apic, APIC_ESR, 0);
    }
}

bool apicAckUnexpected(const struct Apic *apic, unsigned vector) {
    uint32_t word = apicRead(apic, APIC_ISR + vector / 32 * 16);
    if ((word >> (vector % 32) & 1) == 0) {
        return false;
    }
    apicWrite(apic, APIC_EOI, 0);
    return true;
}

void apicBitmapText(const uint32_t words[APIC_VECTOR_WORDS], char text[APIC_BITMAP_TEXT_SIZE]) {
    size_t used = 0;
    for (int i = APIC_VECTOR_WORDS - 1; i >= 0; i--) {
        used += formatText(text + used, APIC_BITMAP_TEXT_SIZE - used, i > 0 ? "%08x," : "%08x", words[i]);
    }
}

static const char *const ERROR_NAMES[APIC_ESR_BITS] = {
    "Send CS error",    "Receive CS error",    "Send accept error",       "Receive accept error",
    "Redirectable IPI", "Send illegal vector", "Received illegal vector", "Illegal register address",
};

void apicErrorText(uint32_t esr, char *text, size_t size) {
    size_t used = 0;
    text[0] = '\0';
    for (unsigned bit = 0; bit < APIC_ESR_BITS && used < size; bit++) {
        if ((esr >> bit & 1) != 0) {
            used += formatText(text + used, size - used, " : %s", ERROR_NAMES[bit]);
        }
    }
}

static bool noX2apic;
static bool noApicTimer;

static const struct Setting APIC_SETTINGS[] = {
    {.name = "nox2apic", .type = SETTING_BOOL, .variable = &noX2apic},
    {.name = "noapictimer", .type = SETTING_BOOL, .variable = &noApicTimer},
    {.name = "nolapic_timer", .type = SETTING_BOOL, .variable = &noApicTimer},
};

bool apicTimerDisabled(void) {
    return noApicTimer;
}

const struct SettingsTable apicSettings = SETTINGS_TABLE(APIC_SETTINGS);

// Each core's APIC (arch/per_core.h): its own registers behind the same ops.
PER_CORE static struct Apic kernelApic;
PER_CORE static unsigned kernelMaxLvt;

static struct Apic *mine(void) {
    return THIS_CORE_POINTER(kernelApic);
}

const struct Apic *apicThisCore(void) {
    return mine();
}

void apicEoi(void) {
    apicWrite(mine(), APIC_EOI, 0);
}

uint32_t apicCoreId(void) {
    const struct Apic *apic = mine();
    return apic->ops->id(apic->context);
}

static void sendOn(const struct Apic *apic, uint32_t destination, uint32_t command) {
    apic->ops->sendIpi(apic->context, destination, command);
    if (apic->ops == &apicXapicOps) {
        xapicWaitIdle(apic->context);
    }
}

static void sendAndWait(uint32_t destination, uint32_t command) {
    sendOn(mine(), destination, command);
}

void apicSendInit(const struct Apic *apic, uint32_t apicId) {
    sendOn(apic, apicId, APIC_LEVEL_TRIGGERED | APIC_ICR_ASSERT | APIC_DELIVERY_INIT);
    sendOn(apic, apicId, APIC_LEVEL_TRIGGERED | APIC_DELIVERY_INIT);
}

// Linux's apic_mem_wait_icr_idle_timeout: 1000 polls 100 us apart. The x2APIC's ICR has no pending bit and reads
// idle at once (Linux skips the wait there).
static constexpr unsigned ICR_IDLE_POLLS = 1000;
static constexpr uint64_t ICR_IDLE_POLL_US = 100;
// Linux's waits around a STARTUP IPI, the old ones with an INIT delay, and its accept_status mask over the ESR (0xef).
static constexpr uint64_t STARTUP_SEND_US = 10;
static constexpr uint64_t STARTUP_ACCEPT_US = 10;
static constexpr uint64_t LEGACY_STARTUP_SEND_US = 300;
static constexpr uint64_t LEGACY_STARTUP_ACCEPT_US = 200;
static constexpr uint32_t STARTUP_ERRORS = 0xef;
static constexpr unsigned STARTUP_IPIS = 2;

static bool waitIcrIdle(const struct Apic *apic, const struct ApicWakeDelays *delays) {
    for (unsigned poll = 0; poll < ICR_IDLE_POLLS; poll++) {
        if ((apicRead(apic, APIC_ICR_LOW) & APIC_DELIVERY_PENDING) == 0) {
            return true;
        }
        delays->delayUs(ICR_IDLE_POLL_US);
    }
    return false;
}

// Linux's erratum 3AP: written before read only past 3 LVTs. Returns what it holds.
static uint32_t clearEsr(const struct Apic *apic, unsigned maxLvt) {
    if (maxLvt > 3) {
        apicWrite(apic, APIC_ESR, 0);
    }
    return apicRead(apic, APIC_ESR);
}

int apicWakeCore(const struct Apic *apic, uint32_t apicId, uint8_t vector, const struct ApicWakeDelays *delays) {
    unsigned maxLvt = apicMaxLvt(apicRead(apic, APIC_VERSION));
    clearEsr(apic, maxLvt);
    apic->ops->sendIpi(apic->context, apicId, APIC_LEVEL_TRIGGERED | APIC_ICR_ASSERT | APIC_DELIVERY_INIT);
    waitIcrIdle(apic, delays);
    delays->delayUs(delays->initUs);
    apic->ops->sendIpi(apic->context, apicId, APIC_LEVEL_TRIGGERED | APIC_DELIVERY_INIT);
    waitIcrIdle(apic, delays);
    bool legacy = delays->initUs != 0;
    for (unsigned startup = 0; startup < STARTUP_IPIS; startup++) {
        clearEsr(apic, maxLvt);
        apic->ops->sendIpi(apic->context, apicId, APIC_DELIVERY_STARTUP | vector);
        delays->delayUs(legacy ? LEGACY_STARTUP_SEND_US : STARTUP_SEND_US);
        bool sent = waitIcrIdle(apic, delays);
        delays->delayUs(legacy ? LEGACY_STARTUP_ACCEPT_US : STARTUP_ACCEPT_US);
        uint32_t errors = clearEsr(apic, maxLvt) & STARTUP_ERRORS;
        if (!sent) {
            logError("APIC never delivered???");
            return -EIO;
        }
        if (errors != 0) {
            logError("APIC delivery error (%x)", errors);
            return -EIO;
        }
    }
    return 0;
}

void apicSelfIpi(unsigned vector) {
    sendAndWait(0, APIC_ICR_SELF | APIC_DELIVERY_FIXED | vector);
}

void apicSendNmi(uint32_t apicId) {
    sendAndWait(apicId, APIC_DELIVERY_NMI);
}

void apicSendIpi(uint32_t apicId, unsigned vector) {
    sendAndWait(apicId, APIC_DELIVERY_FIXED | vector);
}

void apicDisable(void) {
    const struct Apic *apic = mine();
    maskLvts(apic, apicMaxLvt(apicRead(apic, APIC_VERSION)));
    apicWrite(apic, APIC_SVR, apicRead(apic, APIC_SVR) & ~APIC_SVR_ENABLE);
}

bool apicTakenAsLevel(unsigned vector) {
    return (apicRead(mine(), APIC_TMR + vector / 32 * 16) >> (vector % 32) & 1) != 0;
}

static void spuriousInterrupt(struct InterruptFrame *) {
    logInfo("Spurious APIC interrupt (vector 0xFF) on CPU#%u, should never happen.", thisCoreNumber());
}

static void unexpectedInterrupt(struct InterruptFrame *frame) {
    bool acked = apicAckUnexpected(mine(), (unsigned)frame->vector);
    logInfo("Spurious interrupt (vector 0x%02x) on CPU#%u. %s", (unsigned)frame->vector, thisCoreNumber(),
            acked ? "Acked" : "Not pending!");
}

// Linux's error_interrupt; at warning level, where Linux's is debug, as nothing else would show the error.
static void errorInterrupt(struct InterruptFrame *) {
    if (THIS_CORE(kernelMaxLvt) > 3) {
        apicWrite(mine(), APIC_ESR, 0);
    }
    uint32_t esr = apicRead(mine(), APIC_ESR);
    apicEoi();
    char names[256];
    apicErrorText(esr, names, sizeof(names));
    logWarning("APIC error on CPU%u: %02x%s", thisCoreNumber(), esr, names);
}

// Linux's x2apic_hw_locked: MSR 0xbd exists only where IA32_ARCH_CAPABILITIES says so.
static bool x2apicLocked(void) {
    if (!cpuHas(CPU_ARCH_CAPABILITIES)) {
        return false;
    }
    if ((cpuReadMsr(MSR_ARCH_CAPABILITIES) & ARCH_CAPABILITIES_XAPIC_DISABLE) == 0) {
        return false;
    }
    return (cpuReadMsr(MSR_XAPIC_DISABLE_STATUS) & XAPIC_DISABLE_STATUS_LEGACY_DISABLED) != 0;
}

static struct ApicFacts readFacts(bool optOut, bool keepOff) {
    struct ApicFacts facts = {
        .hasX2apic = cpuHas(CPU_X2APIC),
        .base = cpuReadMsr(MSR_APIC_BASE),
        .locked = x2apicLocked(),
        .optOut = optOut,
        .noX2apic = keepOff,
    };
    uint64_t on = APIC_BASE_ENABLE | APIC_BASE_X2APIC;
    if ((facts.base & on) == on) {
        facts.x2apicId = x2apicRead(APIC_ID);
    }
    return facts;
}

// The page's address within the CPU's physical bits: the MSR's upper bits are reserved (Managarm's TODO).
static void useXapic(const struct ApicStartup *startup, uint64_t base) {
    uint64_t physical = base & APIC_BASE_ADDRESS & ((1ull << cpuPhysicalAddressBits()) - 1);
    void *page;
    int error = startup->mapPage(physical, &page);
    if (error != 0) {
        panic("APIC: the xAPIC's page at %#llx not mapped (error %d)", (unsigned long long)physical, error);
    }
    *mine() = (struct Apic){.ops = &apicXapicOps, .context = page};
}

// The boot core's ACPI ID, its MADT entry found by APIC ID; without one only entries for every CPU name it.
static uint32_t bootAcpiId(const struct Madt *madt, uint32_t apicId) {
    for (size_t i = 0; madt != nullptr && i < madt->cpuCount; i++) {
        if (madt->cpus[i].apicId == apicId) {
            return madt->cpus[i].acpiId;
        }
    }
    return MADT_ALL_CPUS;
}

static void logStale(const struct ApicCoreReport *report) {
    char text[APIC_BITMAP_TEXT_SIZE];
    if (report->isrStale) {
        apicBitmapText(report->staleIsr, text);
        logWarning("APIC: Stale ISR: %s", text);
    }
    if (report->irrStale) {
        apicBitmapText(report->staleIrr, text);
        logWarning("APIC: Stale IRR: %s", text);
    }
}

static volatile bool selfIpiTaken;

static void selfIpiInterrupt(struct InterruptFrame *) {
    selfIpiTaken = true;
    apicEoi();
}

static void checkSelfIpi(void) {
    irqSetHandler(VECTOR_IRQ_WORK, selfIpiInterrupt);
    apicSelfIpi(VECTOR_IRQ_WORK);
    cpuInterruptsOn();
    for (unsigned i = 0; i < IRQ_WAIT_POLLS && !selfIpiTaken; i++) {
        cpuRelax();
    }
    cpuInterruptsOff();
    irqSetHandler(VECTOR_IRQ_WORK, nullptr);
    if (!selfIpiTaken) {
        panic("APIC: a self-IPI on vector %#x never came", (unsigned)VECTOR_IRQ_WORK);
    }
    uint32_t inService = apicRead(mine(), APIC_ISR + VECTOR_IRQ_WORK / 32 * 16);
    if ((inService >> (VECTOR_IRQ_WORK % 32) & 1) != 0) {
        panic("APIC: the self-IPI on vector %#x was taken but never ended", (unsigned)VECTOR_IRQ_WORK);
    }
    logInfo("APIC: self-IPI on vector %#x taken and ended", (unsigned)VECTOR_IRQ_WORK);
}

// The boot core's APIC, as every other core takes it: its ops, and the xAPIC's page, at the same address on each.
static struct Apic bootApic;

void apicStartCore(void) {
    bool x2apic = bootApic.ops == &apicX2apicOps;
    struct ApicFacts facts = readFacts(false, !x2apic);
    struct ApicChoice choice = apicChoose(&facts);
    if (choice.x2apic != x2apic) {
        panic("APIC: CPU#%u cannot take the boot core's mode, %s", thisCoreNumber(), bootApic.ops->routing);
    }
    for (unsigned i = 0; i < choice.writeCount; i++) {
        cpuWriteMsr(MSR_APIC_BASE, choice.writes[i]);
    }
    *mine() = bootApic;
    struct ApicCoreReport report;
    apicSetUpCore(mine(), apicLint(nullptr, 0, MADT_ALL_CPUS, false), &report);
    logStale(&report);
    THIS_CORE(kernelMaxLvt) = apicMaxLvt(apicRead(mine(), APIC_VERSION));
}

void apicStart(const struct ApicStartup *startup) {
    struct ApicFacts facts = readFacts(startup->optOut, noX2apic);
    struct ApicChoice choice = apicChoose(&facts);
    for (unsigned i = 0; i < choice.writeCount; i++) {
        cpuWriteMsr(MSR_APIC_BASE, choice.writes[i]);
    }
    apicChoiceLog(&kernelLog, &choice, &facts);
    if (choice.x2apic) {
        *mine() = (struct Apic){.ops = &apicX2apicOps};
    } else {
        useXapic(startup, facts.base);
    }
    bootApic = *mine();
    const struct Madt *madt = startup->madt;
    uint32_t acpiId = bootAcpiId(madt, apicCoreId());
    struct ApicLint lint =
        apicLint(madt != nullptr ? madt->localNmis : nullptr, madt != nullptr ? madt->localNmiCount : 0, acpiId, true);
    struct ApicCoreReport report;
    apicSetUpCore(mine(), lint, &report);
    logStale(&report);
    THIS_CORE(kernelMaxLvt) = apicMaxLvt(apicRead(mine(), APIC_VERSION));
    irqSetHandler(VECTOR_SPURIOUS, spuriousInterrupt);
    irqSetHandler(VECTOR_ERROR, errorInterrupt);
    irqSetUnexpected(unexpectedInterrupt);
    checkSelfIpi();
}
