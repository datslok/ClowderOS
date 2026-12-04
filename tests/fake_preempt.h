// What the tests' preemptSchedule and preemptScheduleIrq do (tests/fake_preempt.c): count each call and pass it to the
// test's functions, if set. A test sets them and clears them (= {}) when done.
#pragma once

struct FakePreempt {
    void (*schedule)(void *context);
    void (*scheduleIrq)(void *context);
    void *context;
    unsigned schedules;
    unsigned interruptSchedules;
};

extern struct FakePreempt fakePreempt;
