// The preemption count (arch/preempt.h) on the tests' thread_local word: the reschedule bit folded in inverted, the
// switch asked for only when nothing holds preemption off, and spinlocks holding it off while held.
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "fake_preempt.h"
#include "test.h"

static void setUp(void) {
    fakePreemptCount = PREEMPT_ENABLED;
    fakePreempt = (struct FakePreempt){};
    fakeInterruptsOn = true;
}

TEST(aCoreStartsWithNothingHoldingPreemptionOffAndNoRescheduleWanted) {
    setUp();
    CHECK_EQUAL(preemptCountValue(), 0);
    CHECK(!needResched());
    CHECK(!inInterrupt());
}

TEST(theRescheduleBitIsFoldedInInvertedSoTheWordIsZeroWhenASwitchIsDue) {
    setUp();
    setNeedResched();
    CHECK(needResched());
    CHECK_EQUAL(preemptCountRead(), 0);
    CHECK_EQUAL(preemptCountValue(), 0);
    clearNeedResched();
    CHECK(!needResched());
    CHECK_EQUAL(preemptCountRead(), PREEMPT_ENABLED);
}

TEST(enablingSwitchesOnlyWhenTheLastHoldEndsWithARescheduleWanted) {
    setUp();
    preemptDisable();
    preemptDisable();
    setNeedResched();
    CHECK_EQUAL(preemptCountValue(), 2);
    preemptEnable();
    CHECK_EQUAL(fakePreempt.schedules, 0);
    preemptEnable();
    CHECK_EQUAL(fakePreempt.schedules, 1);
    CHECK_EQUAL(preemptCountValue(), 0);
}

TEST(enablingWithNoRescheduleWantedDoesNotSwitch) {
    setUp();
    preemptDisable();
    preemptEnable();
    CHECK_EQUAL(fakePreempt.schedules, 0);
    CHECK_EQUAL(preemptCountRead(), PREEMPT_ENABLED);
}

TEST(enablingWithoutTheCheckNeverSwitches) {
    setUp();
    preemptDisable();
    setNeedResched();
    preemptEnableNoResched();
    CHECK_EQUAL(fakePreempt.schedules, 0);
    CHECK(needResched());
}

TEST(hardInterruptsAndNmisCountAsInInterrupt) {
    setUp();
    preemptCountAdd(HARDIRQ_OFFSET);
    CHECK(inInterrupt());
    preemptCountAdd(-HARDIRQ_OFFSET);
    preemptCountAdd(NMI_OFFSET + HARDIRQ_OFFSET);
    CHECK(inInterrupt());
    preemptCountAdd(-(NMI_OFFSET + HARDIRQ_OFFSET));
    CHECK(!inInterrupt());
    CHECK_EQUAL(preemptCountValue() & PREEMPT_MASK, 0);
}

TEST(anInterruptReturningToCodeWithInterruptsOnSwitchesWhenDue) {
    setUp();
    setNeedResched();
    preemptOnInterruptReturn(CPU_FLAGS_INTERRUPTS);
    CHECK_EQUAL(fakePreempt.interruptSchedules, 1);
}

TEST(anInterruptReturningToCodeWithInterruptsOffNeverSwitches) {
    setUp();
    setNeedResched();
    preemptOnInterruptReturn(0);
    CHECK_EQUAL(fakePreempt.interruptSchedules, 0);
}

TEST(anInterruptReturningToCodeHoldingPreemptionOffNeverSwitches) {
    setUp();
    setNeedResched();
    preemptDisable();
    preemptOnInterruptReturn(CPU_FLAGS_INTERRUPTS);
    CHECK_EQUAL(fakePreempt.interruptSchedules, 0);
    preemptEnableNoResched();
    clearNeedResched();
    preemptOnInterruptReturn(CPU_FLAGS_INTERRUPTS);
    CHECK_EQUAL(fakePreempt.interruptSchedules, 0);
}

TEST(aHeldSpinlockHoldsPreemptionOffAndItsReleaseSwitchesWhenDue) {
    setUp();
    struct SpinLock lock = {};
    spinLock(&lock);
    CHECK_EQUAL(preemptCountValue(), 1);
    setNeedResched();
    spinUnlock(&lock);
    CHECK_EQUAL(preemptCountValue(), 0);
    CHECK_EQUAL(fakePreempt.schedules, 1);
}

TEST(aFailedTryLockLeavesTheCountAsItWas) {
    setUp();
    struct SpinLock lock = {};
    REQUIRE(spinTryLock(&lock));
    CHECK_EQUAL(preemptCountValue(), 1);
    CHECK(!spinTryLock(&lock));
    CHECK_EQUAL(preemptCountValue(), 1);
    spinUnlock(&lock);
    CHECK_EQUAL(preemptCountValue(), 0);
}

static bool interruptsOnAtSwitch;

static void noteInterrupts(void *) {
    interruptsOnAtSwitch = fakeInterruptsOn;
}

// Linux's order: the lock released, interrupts restored, then preemption enabled, so the switch it asks for can
// happen at once rather than wait for the next chance.
TEST(anIrqSavingLockEnablesPreemptionAfterRestoringInterrupts) {
    setUp();
    fakePreempt.schedule = noteInterrupts;
    struct SpinLock lock = {};
    uint64_t flags = spinLockIrqSave(&lock);
    CHECK(!fakeInterruptsOn);
    CHECK_EQUAL(preemptCountValue(), 1);
    setNeedResched();
    interruptsOnAtSwitch = false;
    spinUnlockIrqRestore(&lock, flags);
    CHECK_EQUAL(fakePreempt.schedules, 1);
    CHECK(interruptsOnAtSwitch);
    fakePreempt = (struct FakePreempt){};
}
