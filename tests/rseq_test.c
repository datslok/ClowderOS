// rseq(2) (syscall/rseq.h) against Linux v7.4's kernel/rseq.c and include/linux/rseq_entry.h. Windows' own addresses
// lie below 2^47, so they stand in for user memory; missing pages and a real preemption are the boot test's
// (tests/programs/rseq_check.c).
#include "syscall/rseq.h"

#include "arch/preempt.h"
#include "arch/syscall.h"
#include "fake_core.h"
#include "irq/user_fault.h"
#include "lib/errno.h"
#include "lib/rseq.h"
#include "syscall/handlers.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t KERNEL_ADDRESS = 0xffff800000000000;
static constexpr uint32_t SIGNATURE = 0x53053053;
static constexpr uint32_t NO_CORE = 0xffffffff;
static constexpr uint32_t FULL = 64;
static constexpr uint64_t START = 0x401000;
static constexpr uint64_t TIMER_VECTOR = 0xec;

static struct FakeCore core;
static struct Thread *thread;
static alignas(64) union {
    struct RseqArea area;
    unsigned char bytes[128];
} user;
// The abort address is code[1], the signature before it code[0].
static uint32_t code[2];
static struct RseqSection section;
static struct InterruptFrame frame;

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static int64_t call(uint64_t area, uint64_t size, uint64_t flags, uint64_t signature) {
    struct InterruptFrame arguments = {.rdi = area, .rsi = size, .rdx = flags, .r10 = signature};
    return sysRseq(&arguments);
}

// The memory full of old bytes, nothing registered.
static void setUp(void) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    thread = currentThread();
    thread->rseq = (struct RseqState){};
    thread->fatalSignal = 0;
    memset(&user, 0xaa, sizeof user);
}

static void checkIds(uint32_t coreStart, uint32_t coreNow) {
    CHECK_EQUAL(user.area.coreStart, coreStart);
    CHECK_EQUAL(user.area.core, coreNow);
    CHECK_EQUAL(user.area.node, 0u);
    CHECK_EQUAL(user.area.concurrencyId, 0u);
}

// Registered and back in user mode on core 3, then interrupted there at rip, inside a section of 16 bytes or not.
static void interruptedAt(uint32_t size, uint64_t rip) {
    setUp();
    REQUIRE_EQUAL(call(address(&user), size, 0, SIGNATURE), 0);
    frame = (struct InterruptFrame){.vector = SYSCALL_FRAME_VECTOR, .rip = START};
    REQUIRE(rseqResume(thread, &frame, 3));
    code[0] = SIGNATURE;
    section = (struct RseqSection){.start = START, .size = 16, .abort = address(&code[1])};
    user.area.section = address(&section);
    frame = (struct InterruptFrame){.vector = TIMER_VECTOR, .rip = rip};
}

TEST(rseqsNumbersAreLinuxs) {
    CHECK_EQUAL(syscallHandlers[334], sysRseq);
    CHECK_EQUAL(offsetof(struct RseqArea, section), 8u);
    CHECK_EQUAL(offsetof(struct RseqArea, node), 20u);
    CHECK_EQUAL(offsetof(struct RseqArea, concurrencyId), 24u);
    CHECK_EQUAL(offsetof(struct RseqSection, abort), 24u);
}

// Every field but the slice extension's set, no core yet, an old section cleared; the way back writes the core.
TEST(rseqRegistersAnArea) {
    setUp();
    CHECK_EQUAL(call(address(&user), 32, 0, SIGNATURE), 0);
    checkIds(NO_CORE, NO_CORE);
    CHECK_EQUAL(user.area.section, 0u);
    CHECK_EQUAL(user.area.flags, 0u);
    CHECK_EQUAL(user.area.sliceControl, 0xaaaaaaaau);
    CHECK(thread->rseq.switchedOut);
    frame = (struct InterruptFrame){.vector = SYSCALL_FRAME_VECTOR};
    CHECK(rseqResume(thread, &frame, 5));
    checkIds(5, 5);
    CHECK_EQUAL(user.area.flags, 0u);
    CHECK_EQUAL(user.area.sliceControl, 0xaaaaaaaau);
}

// 32 bytes aligned to 32, or at least 33 (AT_RSEQ_FEATURE_SIZE) aligned to 64 (AT_RSEQ_ALIGN).
TEST(rseqRefusesOtherSizesAndAlignments) {
    setUp();
    CHECK_EQUAL(call(address(&user), 31, 0, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user), 0, 0, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user) + 16, 32, 0, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user) + 32, 33, 0, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(KERNEL_ADDRESS, 32, 0, SIGNATURE), (int64_t)-EFAULT);
    // All of the size in user space, not only what is written: its last 64 bytes would hold the fields.
    CHECK_EQUAL(call(0x7fffffffefc0, 128, 0, SIGNATURE), (int64_t)-EFAULT);
    CHECK_EQUAL(call(address(&user), 32, 4, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(thread->rseq.area, 0u);
    CHECK_EQUAL(call(address(&user) + 32, 32, 0, SIGNATURE), 0);
    setUp();
    // The slice extension asked for and not there; the size, flags and signature are 32-bit.
    CHECK_EQUAL(call(address(&user), 33 + (1ull << 32), 2 + (1ull << 32), SIGNATURE + (1ull << 32)), 0);
    CHECK_EQUAL(user.area.flags, 0u);
}

TEST(rseqRefusesASecondRegistration) {
    setUp();
    REQUIRE_EQUAL(call(address(&user), FULL, 0, SIGNATURE), 0);
    CHECK_EQUAL(call(address(&user), FULL, 0, SIGNATURE), (int64_t)-EBUSY);
    CHECK_EQUAL(call(address(&user), FULL, 0, 1), (int64_t)-EPERM);
    CHECK_EQUAL(call(address(&user), 32, 0, 1), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user) + 64, FULL, 0, 1), (int64_t)-EINVAL);
}

TEST(rseqUnregistersOnlyWhatWasRegistered) {
    setUp();
    CHECK_EQUAL(call(0, 0, 1, 0), (int64_t)-EINVAL);
    REQUIRE_EQUAL(call(address(&user), FULL, 0, SIGNATURE), 0);
    CHECK_EQUAL(call(address(&user), FULL, 3, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user) + 64, FULL, 1, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user), 32, 1, SIGNATURE), (int64_t)-EINVAL);
    CHECK_EQUAL(call(address(&user), FULL, 1, 1), (int64_t)-EPERM);
    CHECK_EQUAL(call(address(&user), FULL, 1, SIGNATURE), 0);
    checkIds(0, NO_CORE);
    CHECK_EQUAL(thread->rseq.area, 0u);
    CHECK(!thread->rseq.switchedOut);
    CHECK_EQUAL(call(address(&user), 32, 0, SIGNATURE), 0);
}

TEST(rseqUnregisteringUnreachableMemoryIsFatal) {
    setUp();
    thread->rseq = (struct RseqState){.area = KERNEL_ADDRESS, .size = 32, .signature = SIGNATURE};
    CHECK_EQUAL(call(KERNEL_ADDRESS, 32, 1, SIGNATURE), (int64_t)-EFAULT);
    CHECK_EQUAL(thread->fatalSignal, (int)SIGNAL_SEGV);
}

// From the section's first byte to its last: the thread sent to the abort address, the section cleared, once.
TEST(aThreadInsideItsSectionStartsOver) {
    const uint64_t inside[] = {START, START + 15};
    for (size_t index = 0; index < 2; index++) {
        interruptedAt(FULL, inside[index]);
        CHECK(rseqResume(thread, &frame, 4));
        CHECK_EQUAL(frame.rip, address(&code[1]));
        CHECK_EQUAL(user.area.section, 0u);
        checkIds(4, 4);
    }
    // On the same core too: another thread ran there meanwhile.
    interruptedAt(FULL, START + 1);
    CHECK(rseqResume(thread, &frame, 3));
    CHECK_EQUAL(frame.rip, address(&code[1]));
    interruptedAt(32, START + 1);
    CHECK(rseqResume(thread, &frame, 3));
    CHECK_EQUAL(frame.rip, address(&code[1]));
}

// Its commit done, or not begun: it goes on, the section forgotten, its abort address never looked at.
TEST(aThreadOutsideItsSectionGoesOn) {
    const uint64_t outside[] = {START - 1, START + 16};
    for (size_t index = 0; index < 2; index++) {
        interruptedAt(FULL, outside[index]);
        section.abort = KERNEL_ADDRESS;
        CHECK(rseqResume(thread, &frame, 3));
        CHECK_EQUAL(frame.rip, outside[index]);
        CHECK_EQUAL(user.area.section, 0u);
    }
}

// Linux's user_irq: a section makes no system call, so one switched out in a call is not looked at.
TEST(aSystemCallLeavesTheSectionAlone) {
    const uint32_t sizes[] = {32, FULL};
    for (size_t index = 0; index < 2; index++) {
        interruptedAt(sizes[index], START + 1);
        frame.vector = SYSCALL_FRAME_VECTOR;
        CHECK(rseqResume(thread, &frame, 4));
        CHECK_EQUAL(frame.rip, START + 1);
        CHECK_EQUAL(user.area.section, address(&section));
        checkIds(4, 4);
    }
}

// Refused, the thread unmoved: a kernel address, one with no room for a signature, a wrong signature; a section in
// kernel memory or so high that its fields' addresses wrap to 0 and up.
TEST(aForgedSectionIsRefused) {
    const uint64_t aborts[] = {KERNEL_ADDRESS, 0x7ffffffff000, 3};
    for (size_t index = 0; index < 3; index++) {
        interruptedAt(FULL, START);
        section.abort = aborts[index];
        CHECK(!rseqResume(thread, &frame, 3));
        CHECK_EQUAL(frame.rip, START);
    }
    interruptedAt(FULL, START);
    code[0] = SIGNATURE + 1;
    CHECK(!rseqResume(thread, &frame, 3));
    CHECK_EQUAL(frame.rip, START);
    const uint64_t sections[] = {KERNEL_ADDRESS, 0x7ffffffff000, UINT64_MAX};
    for (size_t index = 0; index < 3; index++) {
        interruptedAt(FULL, START);
        user.area.section = sections[index];
        CHECK(!rseqResume(thread, &frame, 3));
    }
}

// A try that failed after the core was written (a section's page missing) succeeds when made again.
TEST(aFailedResumeCanBeTriedAgain) {
    interruptedAt(FULL, START);
    code[0] = 0;
    CHECK(!rseqResume(thread, &frame, 4));
    checkIds(4, 4);
    code[0] = SIGNATURE;
    CHECK(rseqResume(thread, &frame, 4));
    CHECK_EQUAL(frame.rip, address(&code[1]));
}

// The larger area's behaviour: after a call on the same core nothing is touched; a change of core finds the program
// wrote the kernel's fields, which is fatal.
TEST(theLargerAreaIsWrittenOnlyForANewCore) {
    interruptedAt(FULL, START);
    frame.vector = SYSCALL_FRAME_VECTOR;
    user.area.core = 77;
    CHECK(rseqResume(thread, &frame, 3));
    CHECK_EQUAL(user.area.core, 77u);
    CHECK(!rseqResume(thread, &frame, 4));
    uint32_t *const fields[] = {&user.area.coreStart, &user.area.node, &user.area.concurrencyId};
    for (size_t index = 0; index < 3; index++) {
        interruptedAt(FULL, START);
        *fields[index] = 77;
        CHECK(!rseqResume(thread, &frame, 4));
    }
}

// The first behaviour, which TCMalloc relies on: written after every switch, whatever the program put there.
TEST(theOriginalAreaIsWrittenAfterEverySwitch) {
    interruptedAt(32, START);
    frame.vector = SYSCALL_FRAME_VECTOR;
    memset(&user.area, 0x77, 8);
    user.area.node = 77;
    user.area.concurrencyId = 77;
    CHECK(rseqResume(thread, &frame, 3));
    checkIds(3, 3);
}

TEST(anUnreachableAreaFailsTheResume) {
    setUp();
    thread->rseq = (struct RseqState){.area = KERNEL_ADDRESS, .size = 32, .signature = SIGNATURE};
    frame = (struct InterruptFrame){.vector = SYSCALL_FRAME_VECTOR};
    CHECK(!rseqResume(thread, &frame, 3));
}

static void yieldOnce(void *argument) {
    (void)argument;
    threadYield();
}

// A registered thread is marked as it leaves its core; one that is not registered, never.
TEST(aSwitchMarksARegisteredThread) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct Thread *registered = threadMake(&core.queue, yieldOnce, nullptr, "registered");
    struct Thread *other = threadMake(&core.queue, yieldOnce, nullptr, "other");
    REQUIRE(registered != nullptr && other != nullptr);
    registered->rseq = (struct RseqState){.area = 0x1000, .size = 32};
    threadGet(registered);
    threadGet(other);
    preemptDisable();
    runQueueAdd(&core.queue, registered);
    runQueueAdd(&core.queue, other);
    preemptEnableNoResched();
    for (unsigned turn = 0; turn < 10 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
    CHECK(registered->rseq.switchedOut);
    CHECK(!other->rseq.switchedOut);
    threadPut(registered);
    threadPut(other);
}
