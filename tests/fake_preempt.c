// The fake preemption count's word (tests/fake/arch/preempt_count.h) and the scheduler's two entries arch/preempt.h
// declares, which a test points at its run queue; each call counted.
#include "fake_preempt.h"

#include "arch/preempt.h"

thread_local uint64_t fakePreemptCount = PREEMPT_ENABLED;
struct FakePreempt fakePreempt;

void preemptSchedule(void) {
    fakePreempt.schedules++;
    if (fakePreempt.schedule != nullptr) {
        fakePreempt.schedule(fakePreempt.context);
    }
}

void preemptScheduleIrq(void) {
    fakePreempt.interruptSchedules++;
    if (fakePreempt.scheduleIrq != nullptr) {
        fakePreempt.scheduleIrq(fakePreempt.context);
    }
}
