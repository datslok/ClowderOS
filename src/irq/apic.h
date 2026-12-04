// Each core's local APIC (docs/research/APIC.md): x2APIC whenever the CPU has it and firmware does not opt out
// (FreeBSD's policy), else xAPIC through its page; brought up in Linux's order, its LINT pins from the MADT. Where we
// differ from Linux: Linux turns x2APIC on bare metal only with the IOMMU's interrupt remapping, as the IOAPIC and MSI
// cannot reach APIC IDs above 255 without it; we turn it on and refuse such CPUs until remapping exists, as Linux
// refuses them in a guest (try_to_enable_x2apic). The choice and the bring-up are pure, over a register table, so the
// tests run them on a fake APIC. Cost: nothing at idle; an EOI is one register write.
#pragma once

#include "acpi/madt.h"
#include "arch/apic.h"
#include "settings/settings.h"

#include <stddef.h>
#include <stdint.h>

// How a core's APIC registers are reached: MSRs in x2APIC mode, the page in xAPIC mode, a fake in the tests.
struct ApicOps {
    uint32_t (*read)(void *context, enum ApicRegister reg);
    void (*write)(void *context, enum ApicRegister reg, uint32_t value);
    // An interrupt to the APIC ID destination, command the ICR's low word (vector, delivery, shorthand).
    void (*sendIpi)(void *context, uint32_t destination, uint32_t command);
    // The core's APIC ID: 8 bits in xAPIC mode, 32 in x2APIC.
    uint32_t (*id)(void *context);
    // Linux's name for the routing it implies (apic->name), for "Switched APIC routing to: ".
    const char *routing;
};

struct Apic {
    const struct ApicOps *ops;
    void *context;
};

uint32_t apicRead(const struct Apic *apic, enum ApicRegister reg);
void apicWrite(const struct Apic *apic, enum ApicRegister reg, uint32_t value);

// The x2APIC's ops, over MSRs; their context is unused.
extern const struct ApicOps apicX2apicOps;
// The xAPIC's ops; their context is the page, mapped uncached.
extern const struct ApicOps apicXapicOps;

// What decides the mode, read from the CPU, the firmware's tables and the settings.
struct ApicFacts {
    bool hasX2apic;
    // IA32_APIC_BASE as firmware left it.
    uint64_t base;
    // Firmware locked x2APIC on (MSR 0xbd); nothing can turn it off.
    bool locked;
    // DMAR's x2APIC opt-out flag: the firmware asks the kernel not to turn x2APIC on.
    bool optOut;
    // The nox2apic setting.
    bool noX2apic;
    // The APIC ID, read when firmware left x2APIC on: one above 254 cannot go back to xAPIC.
    uint32_t x2apicId;
};

// Why the mode is what it is, each logged as Linux logs it (apicChoiceLog).
enum ApicReason : uint8_t {
    // The CPU has no x2APIC: xAPIC, nothing said.
    APIC_REASON_NO_X2APIC,
    // We turned x2APIC on: "x2apic enabled".
    APIC_REASON_ENABLED,
    // Firmware left it on, kept: "x2apic: enabled by BIOS, switching to x2apic ops".
    APIC_REASON_BY_FIRMWARE,
    // DMAR's opt-out: xAPIC, "x2apic is disabled because BIOS sets x2apic opt out bit."
    APIC_REASON_OPT_OUT,
    // nox2apic with x2APIC off: xAPIC, nothing said.
    APIC_REASON_SETTING,
    // nox2apic with firmware's x2APIC on: turned off, "x2apic already enabled." then "x2apic disabled".
    APIC_REASON_TURNED_OFF,
    // nox2apic refused, x2APIC kept: locked, "APIC locked in x2apic mode, can't disable"; or the ID too big,
    // "Apicid: %08x, cannot enforce nox2apic".
    APIC_REASON_LOCKED,
    APIC_REASON_ID_TOO_BIG,
};

// The most IA32_APIC_BASE writes a change takes: x2APIC to xAPIC goes through disabled, as the direct step faults.
static constexpr unsigned APIC_BASE_WRITES_MOST = 2;

struct ApicChoice {
    bool x2apic;
    enum ApicReason reason;
    // IA32_APIC_BASE's values to write, in order.
    uint64_t writes[APIC_BASE_WRITES_MOST];
    unsigned writeCount;
};

struct ApicChoice apicChoose(const struct ApicFacts *facts);

struct Log;
void apicChoiceLog(struct Log *log, const struct ApicChoice *choice, const struct ApicFacts *facts);

// The two LINT pins' LVT entries for a core.
struct ApicLint {
    uint32_t lint0;
    uint32_t lint1;
};

// LINT0 ExtINT and LINT1 NMI, masked, unless an MADT NMI entry names the core (its ACPI ID, or every CPU): that pin
// takes NMI, unmasked, with the entry's polarity (conforming is active high); NMI is always edge, as the SDM requires.
// Only the boot core takes the external NMI, as Linux's default (apic_extnmi=bsp): one core reports it, not every one.
// With no NMI entries at all, Linux's fixed wiring: LINT1 NMI on the boot core.
struct ApicLint apicLint(const struct MadtLocalNmi *nmis, size_t count, uint32_t acpiId, bool bootCore);

// What a core's bring-up found, for the log.
struct ApicCoreReport {
    // In service when it started, and still after an EOI each: Linux's "APIC: Stale ISR".
    uint32_t staleIsr[APIC_VECTOR_WORDS];
    bool isrStale;
    // Requested and not yet taken: "APIC: Stale IRR".
    uint32_t staleIrr[APIC_VECTOR_WORDS];
    bool irrStale;
};

// Linux's setup_local_APIC: software-disabled first (a kexec may have left it on), every LVT masked, the TPR at
// APIC_TPR_ACCEPT_ALL, stale in-service vectors given an EOI each, then enabled with the spurious vector, the LINT
// pins as lint says, errors on VECTOR_ERROR with the ESR cleared around it (lapic_setup_esr).
void apicSetUpCore(const struct Apic *apic, struct ApicLint lint, struct ApicCoreReport *report);

enum ApicTimerMode : uint8_t {
    // Counts down from the initial count at the APIC's clock, divided by 1, then fires once.
    APIC_TIMER_ONE_SHOT,
    // Fires once the TSC reaches IA32_TSC_DEADLINE.
    APIC_TIMER_TSC_DEADLINE,
};

// The timer's LVT entry on VECTOR_LOCAL_TIMER in mode, masked or not; nothing armed.
void apicTimerSetUp(const struct Apic *apic, enum ApicTimerMode mode, bool masked);

// A vector no handler owns, as Linux's spurious_interrupt: given an EOI only when the ISR shows it in service (an
// interrupt that came), true; false when it is not (nothing to end). Never called for VECTOR_SPURIOUS, which takes
// none.
bool apicAckUnexpected(const struct Apic *apic, unsigned vector);

// Linux's bitmap form (%256pb): the eight words as hex, highest first, comma-separated. text holds 72 bytes.
static constexpr size_t APIC_BITMAP_TEXT_SIZE = APIC_VECTOR_WORDS * 9;
void apicBitmapText(const uint32_t words[APIC_VECTOR_WORDS], char text[APIC_BITMAP_TEXT_SIZE]);

// The ESR's low eight bits named as Linux's error_interrupt names them, each after " : ", into text of size bytes.
void apicErrorText(uint32_t esr, char *text, size_t size);

// Linux's nox2apic, and its noapictimer and nolapic_timer (disable_apic_timer): every core's timer events then on one
// shared timer (time/broadcast.h), for machines whose APIC timer misbehaves, and for its tests.
extern const struct SettingsTable apicSettings;
bool apicTimerDisabled(void);

// What the kernel's bring-up needs from the rest of the boot.
struct ApicStartup {
    // The MADT's NMI wiring and the boot core's ACPI ID come from it; nullptr without one.
    const struct Madt *madt;
    bool optOut;
    // Maps the xAPIC's page, 4 KiB at physical, uncached: 0 and its address, or an error.
    int (*mapPage)(uint64_t physical, void **address);
};

// The boot core's APIC: the mode chosen and logged, the APIC brought up, the unexpected vectors, spurious ones and
// errors handled, then a self-IPI on VECTOR_IRQ_WORK taken with interrupts on for a moment: the APIC, the gate and the
// EOI proven together. Panics when the self-IPI never comes or the page cannot be mapped: no interrupt would work.
void apicStart(const struct ApicStartup *startup);

// This core's APIC, once apicStart has run.
const struct Apic *apicThisCore(void);

// Ends the interrupt in service on this core.
void apicEoi(void);

// This core's APIC ID, where IOAPIC lines and IPIs are sent.
uint32_t apicCoreId(void);

// The two sends that may come from an NMI or a machine check: they wait, in xAPIC mode, until the IPI has left, as
// Linux's irq_work raise, so a sender they interrupted finds the ICR idle again. A fixed vector to this core, by the
// self shorthand; an NMI to the core apicId (no shorthand: self is invalid with NMI delivery).
void apicSelfIpi(unsigned vector);
void apicSendNmi(uint32_t apicId);

// A fixed interrupt on vector to the core apicId, waited out the same way.
void apicSendIpi(uint32_t apicId, unsigned vector);

// Linux's disable_local_APIC on this core: every LVT masked, then the APIC soft-disabled. An NMI sent to it still
// comes, as Linux's stop_this_cpu relies on (its comment).
void apicDisable(void);

// Linux's send_init_sequence through apic: INIT asserted, then deasserted, to the core apicId, which then waits for a
// STARTUP IPI, as a core never started does. Linux's delay between them is 0 on every CPU since the Pentium Pro.
void apicSendInit(const struct Apic *apic, uint32_t apicId);

// The waits of Linux's wakeup_secondary_cpu_via_init, through the kernel's clock in the kernel.
struct ApicWakeDelays {
    void (*delayUs)(uint64_t us);
    // After INIT: Linux's init_udelay (smp/cores.h's smpInitDelayUs); when not 0, the STARTUP IPIs' old waits too.
    uint64_t initUs;
};

// Linux's wakeup_secondary_cpu_via_init: the ESR cleared, INIT asserted and deasserted, then two STARTUP IPIs naming
// the page vector, each followed by 10 us, a wait for the ICR, 10 us (300 and 200 with an INIT delay) and the ESR
// read. Every x86-64 APIC is integrated, so both are sent. 0; -EIO after "APIC never delivered???" when the ICR stays
// busy 100 ms, or "APIC delivery error (%x)" when the ESR has an error.
int apicWakeCore(const struct Apic *apic, uint32_t apicId, uint8_t vector, const struct ApicWakeDelays *delays);

// Another core's APIC, once the boot core's is up: the boot core's mode, its page if xAPIC, Linux's bring-up with
// both pins masked (only the boot core takes the external NMI and ExtINT). No line logged but stale vectors; panics
// when this core cannot take the boot core's mode.
void apicStartCore(void);

// Whether this core took vector's interrupt as level-triggered (its TMR bit); read before the EOI, which clears it.
bool apicTakenAsLevel(unsigned vector);
