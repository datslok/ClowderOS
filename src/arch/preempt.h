// Kernel preemption's count, as Linux's on x86-64 (docs/research/SCHEDULER.md): a word a core whose low bits count
// why the core may not switch threads now (spinlocks held, interrupt handlers running) and whose top bit says no
// reschedule is wanted, inverted, so one decrement reaching zero says both that the core may switch and that it
// should. A core's, not a thread's, as Linux's: every switch happens at the same count (PREEMPT_SWITCH_COUNT), so no
// thread's needs saving.
#pragma once

#include "arch/interrupt_flag.h"
#include "arch/preempt_count.h"

#include <stdint.h>

// Linux's layout on x86-64 (include/linux/preempt.h): preemption 8 bits, soft interrupts 8, hard interrupts held off
// 8 (unused here), hard interrupts 4, NMIs 4; the reschedule bit at 63.
static constexpr uint64_t PREEMPT_OFFSET = 1;
static constexpr uint64_t PREEMPT_MASK = 0xff;
static constexpr uint64_t SOFTIRQ_MASK = 0xff00;
static constexpr uint64_t HARDIRQ_OFFSET = 1ULL << 24;
static constexpr uint64_t HARDIRQ_MASK = 0x0f00'0000;
static constexpr uint64_t NMI_OFFSET = 1ULL << 28;
static constexpr uint64_t NMI_MASK = 0xf000'0000;
static constexpr uint64_t PREEMPT_NEED_RESCHED = 1ULL << 63;
// Nothing holding preemption off, no reschedule wanted: a core's first value.
static constexpr uint64_t PREEMPT_ENABLED = PREEMPT_NEED_RESCHED;
// Where every switch happens, Linux's FORK_PREEMPT_COUNT: the scheduler's own hold and its run queue's lock.
static constexpr uint64_t PREEMPT_SWITCH_COUNT = 2 * PREEMPT_OFFSET;

// Defined by sched/, the layer that switches: Linux's preempt_schedule, from preemptEnable reaching zero; and its
// preempt_schedule_irq, on an interrupt's return.
void preemptSchedule(void);
void preemptScheduleIrq(void);

// The count without the reschedule bit, Linux's preempt_count.
static inline uint64_t preemptCountValue(void) {
    return preemptCountRead() & ~PREEMPT_NEED_RESCHED;
}

static inline bool needResched(void) {
    return (preemptCountRead() & PREEMPT_NEED_RESCHED) == 0;
}

static inline void setNeedResched(void) {
    preemptCountAnd(~PREEMPT_NEED_RESCHED);
}

static inline void clearNeedResched(void) {
    preemptCountOr(PREEMPT_NEED_RESCHED);
}

// The instructions' memory clobbers keep the compiler's accesses inside, as Linux's barrier().
static inline void preemptDisable(void) {
    preemptCountAdd(PREEMPT_OFFSET);
}

// Without the check, for the scheduler's own paths, which check after (Linux's sched_preempt_enable_no_resched).
static inline void preemptEnableNoResched(void) {
    preemptCountAdd(-PREEMPT_OFFSET);
}

// Reaching zero with a reschedule wanted switches here, if interrupts are on (preemptSchedule checks).
static inline void preemptEnable(void) {
    if (preemptCountDecrementToZero()) {
        preemptSchedule();
    }
}

// In an interrupt handler or an NMI, Linux's in_interrupt.
static inline bool inInterrupt(void) {
    return (preemptCountValue() & (NMI_MASK | HARDIRQ_MASK | SOFTIRQ_MASK)) != 0;
}

// Linux's irqentry_exit_cond_resched: an interrupt returning to code that had interrupts on, nothing holding
// preemption off and a reschedule wanted, which the folded bit makes the whole word zero.
static inline void preemptOnInterruptReturn(uint64_t interruptedFlags) {
    if ((interruptedFlags & CPU_FLAGS_INTERRUPTS) != 0 && preemptCountRead() == 0) {
        preemptScheduleIrq();
    }
}
