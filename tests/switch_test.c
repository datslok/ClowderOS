// The switch between two stacks (arch/switch.h): a new thread's first frame, then the real assembly run on Windows,
// a test thread on a heap stack switching back and forth with the test.
#include "arch/switch.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>

static constexpr size_t STACK_BYTES = 16384;

[[gnu::sysv_abi]] static void neverRun(void *, void *) {}

TEST(aNewThreadsFrameReturnsIntoTheStartWithItsFunctionAndArgument) {
    alignas(16) static uint8_t stack[256];
    uintptr_t top = (uintptr_t)stack + sizeof(stack);
    int argument = 0;
    uintptr_t pointer = archSwitchFrameInit(top, neverRun, &argument);
    const struct SwitchFrame *frame = (const struct SwitchFrame *)pointer;
    CHECK_EQUAL(frame->returnAddress, (uint64_t)(uintptr_t)archThreadStart);
    CHECK_EQUAL(frame->rbx, (uint64_t)(uintptr_t)neverRun);
    CHECK_EQUAL(frame->r12, (uint64_t)(uintptr_t)&argument);
    // The frame chain ends at the start: an unwinder stops at a frame pointer of 0.
    CHECK_EQUAL(frame->rbp, 0);
}

TEST(aNewThreadsFirstCallIsMadeOnAnAlignedStack) {
    alignas(16) static uint8_t stack[256];
    uintptr_t top = (uintptr_t)stack + sizeof(stack);
    uintptr_t pointer = archSwitchFrameInit(top, neverRun, nullptr);
    // Past the frame's return address the start calls: the ABI wants 16-byte alignment before a call.
    CHECK_EQUAL((pointer + sizeof(struct SwitchFrame)) % 16, 0);
    CHECK(pointer + sizeof(struct SwitchFrame) <= top);
    CHECK(pointer >= top - 128);
}

// The test's side and the thread's: each saved stack pointer, and what each saw.
static uintptr_t testStack;
static uintptr_t threadStack;
static void *threadFrom;
static void *threadArgument;
static int threadSteps;
static uint64_t threadLocalAfter;

[[gnu::sysv_abi, gnu::noinline]] static void pingPong(void *from, void *argument) {
    threadFrom = from;
    threadArgument = argument;
    // A value the compiler keeps in a callee-saved register across the switch, then checks.
    volatile uint64_t local = 0x1234'5678'9abc'def0;
    uint64_t kept = local * 3;
    for (;;) {
        threadSteps++;
        archSwitchStacks(&threadStack, testStack, (void *)&threadStack);
        threadLocalAfter = kept;
    }
}

TEST(switchingRunsTheNewThreadAndComesBackWithWhoSwitched) {
    uint8_t *stack = malloc(STACK_BYTES);
    REQUIRE(stack != nullptr);
    int argument = 0;
    threadStack = archSwitchFrameInit((uintptr_t)stack + STACK_BYTES, pingPong, &argument);
    threadSteps = 0;
    threadLocalAfter = 0;

    void *from = archSwitchStacks(&testStack, threadStack, (void *)&testStack);
    CHECK_EQUAL(from, (void *)&threadStack);
    CHECK_EQUAL(threadSteps, 1);
    CHECK_EQUAL(threadFrom, (void *)&testStack);
    CHECK_EQUAL(threadArgument, (void *)&argument);

    from = archSwitchStacks(&testStack, threadStack, (void *)&testStack);
    CHECK_EQUAL(from, (void *)&threadStack);
    CHECK_EQUAL(threadSteps, 2);
    CHECK_EQUAL(threadLocalAfter, 0x1234'5678'9abc'def0ull * 3);
    free(stack);
}

// The test's own callee-saved registers survive a round trip through the thread.
TEST(theSwitchersRegistersSurviveTheRoundTrip) {
    uint8_t *stack = malloc(STACK_BYTES);
    REQUIRE(stack != nullptr);
    threadStack = archSwitchFrameInit((uintptr_t)stack + STACK_BYTES, pingPong, nullptr);
    volatile uint64_t seed = 77;
    uint64_t values[6];
    for (int index = 0; index < 6; index++) {
        values[index] = seed * (uint64_t)(index + 3);
    }
    archSwitchStacks(&testStack, threadStack, nullptr);
    archSwitchStacks(&testStack, threadStack, nullptr);
    for (int index = 0; index < 6; index++) {
        CHECK_EQUAL(values[index], 77u * (uint64_t)(index + 3));
    }
    free(stack);
}
