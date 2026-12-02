// Real Windows threads for the tests of code cores share (the spinlocks): each stands in for a core.
#pragma once

#include <stdint.h>

struct TestThread;

// Starts run(argument) on a new thread; nullptr if Windows cannot.
struct TestThread *testThreadStart(void (*run)(void *argument), void *argument);

// Waits for the thread to end and frees it; false if it has not ended within the limit (a deadlock), which a test
// REQUIREs, so a broken lock fails the test instead of hanging the run.
bool testThreadJoin(struct TestThread *thread);

// Gives the processor to another thread, for loops waiting on one.
void testThreadYield(void);

// Milliseconds from a steady clock, only to give up on a wait that will never end (a deadlock): no test's result
// depends on it.
uint64_t testThreadNow_ms(void);

// How long a wait or a join lasts before a test gives up on it: seconds past any that will end.
static constexpr uint64_t TEST_WAIT_LIMIT_MS = 5'000;

// Waits until condition holds; the test stops if it never does.
#define TEST_WAIT_FOR(condition)                                                                                       \
    do {                                                                                                               \
        uint64_t started_ = testThreadNow_ms();                                                                        \
        while (!(condition)) {                                                                                         \
            REQUIRE(testThreadNow_ms() - started_ < TEST_WAIT_LIMIT_MS);                                               \
            testThreadYield();                                                                                         \
        }                                                                                                              \
    } while (0)
