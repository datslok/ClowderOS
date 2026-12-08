// A process's limits (proc/limits.h) and prlimit64(2), getrlimit(2), setrlimit(2), against Linux v6.12's kernel/sys.c,
// INIT_RLIMITS (include/asm-generic/resource.h) and fork_init. What the memory limits refuse:
// tests/memory_limits_test.c.
#include "fake_core.h"
#include "lib/errno.h"
#include "proc/process.h"
#include "sched/kernel_sched.h"
#include "syscall/handlers.h"
#include "test.h"

static constexpr uint64_t KERNEL_ADDRESS = 0xffff800000000000;
// 4 GiB: 32768 threads' stacks fill an eighth.
static constexpr uint64_t RAM_PAGES = 1ull << 20;
static constexpr uint64_t OTHER_ID = 70;

static struct FakeCore core;
static struct Process process;
static struct Process otherProcess;
static struct Thread other;

// The kernel's lookup, stood in for: one other thread.
struct Thread *threadFind(uint32_t id) {
    if (id != OTHER_ID) {
        return nullptr;
    }
    threadGet(&other);
    return &other;
}

static void setUp(void) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    limitsSetDefaults(RAM_PAGES);
    other = (struct Thread){.id = OTHER_ID};
    refcountInit(&other.references, 1);
    processStart(&otherProcess, &other);
    processStart(&process, currentThread());
}

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static int64_t prlimit(uint64_t id, uint64_t resource, const void *new, const void *old) {
    struct InterruptFrame frame = {.rdi = id, .rsi = resource, .rdx = address(new), .r10 = address(old)};
    return sysPrlimit64(&frame);
}

static void checkLimit(uint64_t id, uint64_t resource, uint64_t soft, uint64_t hard) {
    struct ResourceLimit limit = {};
    CHECK_EQUAL(prlimit(id, resource, nullptr, &limit), 0);
    CHECK_EQUAL(limit.soft, soft);
    CHECK_EQUAL(limit.hard, hard);
}

TEST(theLimitCallsHaveLinuxsNumbers) {
    CHECK_EQUAL(syscallHandlers[97], sysGetrlimit);
    CHECK_EQUAL(syscallHandlers[160], sysSetrlimit);
    CHECK_EQUAL(syscallHandlers[302], sysPrlimit64);
}

TEST(aProcessStartsWithLinuxsLimits) {
    setUp();
    static const struct ResourceLimit EXPECTED[16] = {
        {UINT64_MAX, UINT64_MAX},
        {UINT64_MAX, UINT64_MAX},
        {UINT64_MAX, UINT64_MAX},
        {8 << 20, UINT64_MAX},
        {0, UINT64_MAX},
        {UINT64_MAX, UINT64_MAX},
        {16384, 16384},
        {1024, 4096},
        {8 << 20, 8 << 20},
        {UINT64_MAX, UINT64_MAX},
        {UINT64_MAX, UINT64_MAX},
        {16384, 16384},
        {819200, 819200},
        {0, 0},
        {0, 0},
        {UINT64_MAX, UINT64_MAX},
    };
    for (uint64_t resource = 0; resource < 16; resource++) {
        checkLimit(0, resource, EXPECTED[resource].soft, EXPECTED[resource].hard);
    }
}

// set_max_threads' bounds, halved: 20 threads, and FUTEX_TID_MASK.
TEST(theProcessLimitFollowsTheRam) {
    limitsSetDefaults(1);
    CHECK_EQUAL(limitsDefault(RLIMIT_NPROC).soft, 10u);
    limitsSetDefaults(1ull << 40);
    CHECK_EQUAL(limitsDefault(RLIMIT_SIGPENDING).hard, 0x1fffffffu);
}

// The old limit answered as the new one is set, in one place or two; the other process keeps its own.
TEST(prlimitSwapsALimit) {
    setUp();
    struct ResourceLimit limit = {.soft = 5, .hard = 10};
    CHECK_EQUAL(prlimit(0, RLIMIT_STACK, &limit, &limit), 0);
    CHECK_EQUAL(limit.soft, 8u << 20);
    CHECK_EQUAL(limit.hard, UINT64_MAX);
    checkLimit(0, RLIMIT_STACK, 5, 10);
    CHECK_EQUAL(processLimit(RLIMIT_STACK).soft, 5u);
    checkLimit(OTHER_ID, RLIMIT_STACK, 8 << 20, UINT64_MAX);
    // Root may raise a hard limit.
    limit = (struct ResourceLimit){.soft = 11, .hard = 12};
    CHECK_EQUAL(prlimit(0, RLIMIT_STACK, &limit, nullptr), 0);
    checkLimit(0, RLIMIT_STACK, 11, 12);
    CHECK_EQUAL(prlimit(0, RLIMIT_STACK, nullptr, nullptr), 0);
}

TEST(prlimitChangesAnotherProcess) {
    setUp();
    const struct ResourceLimit limit = {.soft = 1, .hard = 2};
    CHECK_EQUAL(prlimit(OTHER_ID, RLIMIT_AS, &limit, nullptr), 0);
    checkLimit(OTHER_ID, RLIMIT_AS, 1, 2);
    checkLimit(0, RLIMIT_AS, UINT64_MAX, UINT64_MAX);
    // Each find let go of again.
    CHECK_EQUAL(other.references.refs, 1);
}

// The new limit read first, then the ID, then the resource, then the values; the old address last, the change made.
TEST(prlimitRefusesInLinuxsOrder) {
    setUp();
    const void *bad = (const void *)(uintptr_t)KERNEL_ADDRESS;
    const struct ResourceLimit crossed = {.soft = 2, .hard = 1};
    CHECK_EQUAL(prlimit(9, 16, bad, nullptr), (int64_t)-EFAULT);
    CHECK_EQUAL(prlimit(9, 16, &crossed, nullptr), (int64_t)-ESRCH);
    CHECK_EQUAL(prlimit(UINT64_MAX, 0, nullptr, nullptr), (int64_t)-ESRCH);
    CHECK_EQUAL(prlimit(0, 16, nullptr, bad), (int64_t)-EINVAL);
    CHECK_EQUAL(prlimit(0, RLIMIT_NOFILE, &crossed, nullptr), (int64_t)-EINVAL);
    const struct ResourceLimit files = {.soft = 1, .hard = (1 << 20) + 1};
    CHECK_EQUAL(prlimit(0, RLIMIT_NOFILE, &files, nullptr), (int64_t)-EPERM);
    checkLimit(0, RLIMIT_NOFILE, 1024, 4096);
    const struct ResourceLimit most = {.soft = 1, .hard = 1 << 20};
    CHECK_EQUAL(prlimit(0, RLIMIT_NOFILE, &most, bad), (int64_t)-EFAULT);
    checkLimit(0, RLIMIT_NOFILE, 1, 1 << 20);
    // The ID and the resource are 32-bit.
    checkLimit(1ull << 32, (1ull << 32) + RLIMIT_NOFILE, 1, 1 << 20);
}

TEST(getrlimitAndSetrlimitAreTheRunningProcesss) {
    setUp();
    struct ResourceLimit limit = {.soft = 3, .hard = 4};
    struct InterruptFrame frame = {.rdi = RLIMIT_CORE, .rsi = address(&limit)};
    CHECK_EQUAL(sysSetrlimit(&frame), 0);
    limit = (struct ResourceLimit){};
    CHECK_EQUAL(sysGetrlimit(&frame), 0);
    CHECK_EQUAL(limit.soft, 3u);
    CHECK_EQUAL(limit.hard, 4u);
    // Setting reads the limit before the resource is looked at; getting writes it after.
    frame = (struct InterruptFrame){.rdi = 16, .rsi = KERNEL_ADDRESS};
    CHECK_EQUAL(sysSetrlimit(&frame), (int64_t)-EFAULT);
    CHECK_EQUAL(sysGetrlimit(&frame), (int64_t)-EINVAL);
    frame.rdi = RLIMIT_CORE;
    CHECK_EQUAL(sysGetrlimit(&frame), (int64_t)-EFAULT);
}

// No process: the defaults, whatever is set.
TEST(aKernelThreadHasTheDefaults) {
    setUp();
    other.process = nullptr;
    const struct ResourceLimit limit = {.soft = 1, .hard = 2};
    CHECK_EQUAL(prlimit(OTHER_ID, RLIMIT_STACK, &limit, nullptr), 0);
    checkLimit(OTHER_ID, RLIMIT_STACK, 8 << 20, UINT64_MAX);
    CHECK_EQUAL(prlimit(OTHER_ID, 16, &limit, nullptr), (int64_t)-EINVAL);
    currentThread()->process = nullptr;
    CHECK_EQUAL(processLimit(RLIMIT_STACK).soft, 8u << 20);
}
