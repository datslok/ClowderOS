// The HPET's registers (IA-PC HPET 1.0a, 2.3) checked and set counting by Linux's hpet_enable (docs/research/HPET.md):
// a counter of at least 10 MHz in the chipset, a clock for machines whose TSC cannot be one. Pure: the registers are
// reached through the caller's functions, so the tests hand it a fake HPET. Where it lies: acpi/hpet.h.
#pragma once

#include <stdint.h>

// The registers' offsets and the block's size (Linux's asm/hpet.h).
static constexpr unsigned HPET_SIZE = 1024;
static constexpr unsigned HPET_ID = 0x000;
static constexpr unsigned HPET_PERIOD = 0x004;
static constexpr unsigned HPET_CFG = 0x010;
static constexpr unsigned HPET_COUNTER = 0x0f0;
static inline unsigned hpetChannelConfig(unsigned channel) {
    return 0x100 + 0x20 * channel;
}

// The capabilities' low half.
static constexpr uint32_t HPET_ID_NUMBER = 0x1f00;
static constexpr unsigned HPET_ID_NUMBER_SHIFT = 8;
static constexpr uint32_t HPET_ID_64BIT = 1u << 13;

static constexpr uint32_t HPET_CFG_ENABLE = 1u << 0;
static constexpr uint32_t HPET_CFG_LEGACY = 1u << 1;

// A channel's configuration bits.
static constexpr uint32_t HPET_TN_LEVEL = 0x0002;
static constexpr uint32_t HPET_TN_ENABLE = 0x0004;
static constexpr uint32_t HPET_TN_PERIODIC = 0x0008;
static constexpr uint32_t HPET_TN_PERIODIC_CAP = 0x0010;
static constexpr uint32_t HPET_TN_64BIT_CAP = 0x0020;
static constexpr uint32_t HPET_TN_32BIT = 0x0100;
static constexpr uint32_t HPET_TN_ROUTE = 0x3e00;
static constexpr uint32_t HPET_TN_FSB = 0x4000;
static constexpr uint32_t HPET_TN_FSB_CAP = 0x8000;

// Linux's bounds on the period, in femtoseconds: the spec's 100 ns (10 MHz) at most, and 0.1 ns at least, below which
// a 32-bit counter would wrap in under half a second.
static constexpr uint32_t HPET_MIN_PERIOD = 100'000;
static constexpr uint32_t HPET_MAX_PERIOD = 100'000'000;
static constexpr uint64_t FS_PER_SECOND = 1'000'000'000'000'000;

// Linux's hpet_cfg_working: AMD's SB700 emulates the HPET in SMM, whose first access reads all ones a while.
static constexpr unsigned HPET_CFG_TRIES = 1000;
// Linux's hpet_counting: how long the counter is given to move, in TSC cycles (50 µs at 4 GHz, 200 µs at 1 GHz), as
// the TSC's rate is not known yet.
static constexpr uint64_t HPET_COUNTING_CYCLES = 200'000;

struct HpetRegisters {
    uint32_t (*read)(void *context, unsigned offset);
    void (*write)(void *context, unsigned offset, uint32_t value);
    uint64_t (*readTsc)(void *context);
    void *context;
};

struct Hpet {
    uint32_t periodFs;
    // 10^15 over the period, truncated as Linux's.
    uint64_t hz;
    unsigned channels;
    // The counter has 64 bits (COUNT_SIZE_CAP), so it is read whole.
    bool wide;
};

// Linux's hpet_enable once mapped: the configuration register read until it is not all ones; the period within its
// bounds; counting and legacy routing off, each channel's enable, level and FSB bits cleared, other bits Linux does not
// know warned of; the counter restarted from 0 and seen to move. 0 with the HPET counting; -ENODEV, warned in Linux's
// words (a period out of bounds in ours: Linux says nothing), and the HPET left alone from there.
int hpetStart(struct Hpet *hpet, const struct HpetRegisters *registers);

// The HPET's events (docs/research/TIMER_BROADCAST.md): comparator 0 as one timer for every core, when the APIC
// timer cannot be used, as Linux's legacy "hpet" clockevent.
static constexpr uint32_t HPET_ID_LEGSUP = 1u << 15;
static inline unsigned hpetChannelComparator(unsigned channel) {
    return 0x108 + 0x20 * channel;
}
// Linux's: a comparator matches on equality only, a write may land two cycles late (ATI, ICH9, ICH10) and an NMI or
// SMI may fall between reading the counter and writing; so fewer than HPET_MIN_CYCLES left after the write counts as
// missed. HPET_MIN_PROG_DELTA is the least wait armed (13.4 µs at 14.318 MHz), 0x7fffffff the most (150 s there).
static constexpr uint32_t HPET_MIN_CYCLES = 128;
static constexpr uint32_t HPET_MIN_PROG_DELTA = HPET_MIN_CYCLES + (HPET_MIN_CYCLES >> 1);
static constexpr uint32_t HPET_MAX_PROG_DELTA = 0x7fffffff;

// Channel 0, the comparator armed and disarmed; enabled says whether its interrupt is on.
struct HpetEvent {
    const struct HpetRegisters *registers;
    bool enabled;
};

// Linux's hpet_legacy_clockevent_register and its one-shot state: the legacy route on (channel 0 to ISA IRQ 0,
// channel 1 to IRQ 8, the PIT's and the RTC's outputs cut), channel 0 one-shot, 32-bit, edge, its interrupt off until
// armed. 0; -ENODEV when the HPET has no legacy route (Linux then uses the PIT).
int hpetEventStart(struct HpetEvent *event, const struct HpetRegisters *registers, uint32_t id);

// Channel 0 armed cycles ahead, clamped to HPET_MIN_PROG_DELTA ... HPET_MAX_PROG_DELTA, with Linux's check; a missed
// arming is tried again at twice the wait, as FreeBSD's hpet_start, so it never gives up. The retries made.
unsigned hpetEventArm(struct HpetEvent *event, uint64_t cycles);

// Channel 0's interrupt off: else the 32-bit comparator would match again each time the counter wraps (43 s at
// 100 MHz), and an idle machine would wake for nothing.
void hpetEventStop(struct HpetEvent *event);

// The HPET's cycles at hz in ns, rounded up so the interrupt never comes before its time.
uint64_t hpetCyclesFor(uint64_t ns, uint64_t hz);

// Linux's hpet_is_pc10_damaged: on Intel the HPET stops counting in package C10, so where MWAIT offers PC10's
// substates (CPUID 5: ECX's extensions and interrupt-break bits, EDX bits 31:28) the HPET is not used.
// hpetPc10Supported says whether to look at MSR_PKG_CST_CONFIG_CONTROL; hpetPc10Enabled whether its limit allows PC10.
static constexpr uint32_t MSR_PKG_CST_CONFIG_CONTROL = 0xe2;
bool hpetPc10Supported(bool intel, bool mwait, uint32_t cpuid5Ecx, uint32_t cpuid5Edx);
bool hpetPc10Enabled(uint64_t pkgCstConfig);
