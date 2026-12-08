// The local APIC's registers and bits (Intel SDM vol. 3, the APIC chapter; Linux's apicdef.h names in comments;
// docs/research/APIC.md). Registers are named by their xAPIC offset in the 4 KiB page; in x2APIC mode the same
// register is MSR 0x800 + offset / 16, as Linux's apic.h computes it.
#pragma once

#include <stdint.h>

// IA32_APIC_BASE: the BSP flag, x2APIC mode (EXTD), the APIC enabled (EN), the xAPIC page's address.
static constexpr uint32_t MSR_APIC_BASE = 0x1b;
static constexpr uint64_t APIC_BASE_BSP = 1ull << 8;
static constexpr uint64_t APIC_BASE_X2APIC = 1ull << 10;
static constexpr uint64_t APIC_BASE_ENABLE = 1ull << 11;
static constexpr uint64_t APIC_BASE_ADDRESS = ~0xfffull;

// IA32_ARCH_CAPABILITIES bit 21 says MSR 0xbd exists; its bit 0 says firmware locked the APIC in x2APIC mode.
static constexpr uint32_t MSR_ARCH_CAPABILITIES = 0x10a;
static constexpr uint64_t ARCH_CAPABILITIES_XAPIC_DISABLE = 1ull << 21;
// Its bit 0: the CPU has no Meltdown (rogue data cache load; mm/pti.h).
static constexpr uint64_t ARCH_CAPABILITIES_RDCL_NO = 1ull << 0;
static constexpr uint32_t MSR_XAPIC_DISABLE_STATUS = 0xbd;
static constexpr uint64_t XAPIC_DISABLE_STATUS_LEGACY_DISABLED = 1ull << 0;

static constexpr uint32_t X2APIC_MSR_BASE = 0x800;

enum ApicRegister : uint32_t {
    APIC_ID = 0x20,
    APIC_VERSION = 0x30,
    APIC_TPR = 0x80,
    APIC_EOI = 0xb0,
    APIC_SVR = 0xf0,
    // Eight 32-bit words each, 0x10 apart: the vectors in service, their trigger modes, those requested.
    APIC_ISR = 0x100,
    APIC_TMR = 0x180,
    APIC_IRR = 0x200,
    APIC_ESR = 0x280,
    APIC_LVT_CMCI = 0x2f0,
    APIC_ICR_LOW = 0x300,
    // xAPIC only: x2APIC's ICR is one 64-bit MSR, the destination in its high half.
    APIC_ICR_HIGH = 0x310,
    APIC_LVT_TIMER = 0x320,
    APIC_LVT_THERMAL = 0x330,
    APIC_LVT_PMC = 0x340,
    APIC_LVT_LINT0 = 0x350,
    APIC_LVT_LINT1 = 0x360,
    APIC_LVT_ERROR = 0x370,
    // The timer's initial count (a write starts it, 0 stops it), its current count, its divider (Linux's TMICT,
    // TMCCT, TDCR).
    APIC_TIMER_INITIAL = 0x380,
    APIC_TIMER_CURRENT = 0x390,
    APIC_TIMER_DIVIDE = 0x3e0,
};

// The LVT timer's mode, bits 17-18: one-shot is 0, the TSC deadline 2 (Linux's APIC_LVT_TIMER_TSCDEADLINE).
static constexpr uint32_t APIC_LVT_TIMER_TSC_DEADLINE = 2u << 17;
// The divider's encoding for 1 (Linux's APIC_TDR_DIV_1): the timer counts at the APIC's own clock.
static constexpr uint32_t APIC_TIMER_DIVIDE_1 = 0xb;
// IA32_TSC_DEADLINE: the timer fires once the TSC reaches it, then clears it; 0 disarms (Intel SDM vol. 3A).
static constexpr uint32_t MSR_TSC_DEADLINE = 0x6e0;

// The eight words of ISR, TMR and IRR.
static constexpr unsigned APIC_VECTOR_WORDS = 8;

// The version register: the highest LVT entry's index in bits 16-23 (Linux's GET_APIC_MAXLVT).
static inline unsigned apicMaxLvt(uint32_t version) {
    return version >> 16 & 0xff;
}

// SVR: software enable, and EOI broadcast suppression, which we leave off (Linux never sets it).
static constexpr uint32_t APIC_SVR_ENABLE = 1u << 8;
static constexpr uint32_t APIC_SVR_SUPPRESS_EOI_BROADCAST = 1u << 12;

// An LVT entry or the ICR's low word: the vector, the delivery mode, the pin's polarity and trigger, the mask.
static constexpr uint32_t APIC_VECTOR_MASK = 0xff;
static constexpr uint32_t APIC_DELIVERY_FIXED = 0x000;
static constexpr uint32_t APIC_DELIVERY_NMI = 0x400;
static constexpr uint32_t APIC_DELIVERY_INIT = 0x500;
// A STARTUP IPI: the vector is the page number where the woken core starts, in real mode.
static constexpr uint32_t APIC_DELIVERY_STARTUP = 0x600;
static constexpr uint32_t APIC_DELIVERY_EXTINT = 0x700;
// The ICR's level bit: set to assert INIT, clear to deassert it (Linux's APIC_INT_ASSERT).
static constexpr uint32_t APIC_ICR_ASSERT = 1u << 14;
static constexpr uint32_t APIC_DELIVERY_PENDING = 1u << 12;
static constexpr uint32_t APIC_ACTIVE_LOW = 1u << 13;
static constexpr uint32_t APIC_LEVEL_TRIGGERED = 1u << 15;
static constexpr uint32_t APIC_LVT_MASKED = 1u << 16;
// The ICR's destination shorthand, bits 19:18 (none, self, all, all but self); self is invalid with NMI delivery
// (SDM tables 13-3, 13-4), so a core sends itself an NMI by its own APIC ID.
static constexpr uint32_t APIC_ICR_SHORTHAND = 3u << 18;
static constexpr uint32_t APIC_ICR_SELF = 1u << 18;

// The TPR's priority class (vector / 16) below which nothing is taken: 1, so vectors 16-31, which would look like
// exceptions, never come (Linux's setup_local_APIC).
static constexpr uint32_t APIC_TPR_ACCEPT_ALL = 0x10;

// The ESR's bits, Linux's error_interrupt names.
static constexpr unsigned APIC_ESR_BITS = 8;

static inline uint32_t x2apicRead(enum ApicRegister reg) {
    uint32_t low;
    uint32_t high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(X2APIC_MSR_BASE + reg / 16));
    return low;
}

static inline void x2apicWrite(enum ApicRegister reg, uint64_t value) {
    __asm__ volatile("wrmsr"
                     :
                     : "c"(X2APIC_MSR_BASE + reg / 16), "a"((uint32_t)value), "d"((uint32_t)(value >> 32))
                     : "memory");
}
