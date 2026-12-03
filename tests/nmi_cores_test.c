// The NMI with two cores at once (irq/nmi.h), on real Windows threads standing in for them: port 0x61, which says why
// a platform NMI came, read and handled by one core at a time, as Linux's nmi_reason_lock.
#include "arch/spinlock.h"
#include "fake_system_port.h"
#include "irq/nmi.h"
#include "log/log.h"
#include "test.h"
#include "thread_helpers.h"

static constexpr unsigned CORES = 2;
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

static char logStorage[8192];
static struct Log log;
static char deferredStorage[CORES][4096];
static struct NmiHandlers handlers;
static struct NmiCore cores[CORES];
static struct InterruptFrame frames[CORES];

static void showNothing(struct Log *, const struct InterruptFrame *) {}

// A system-error handler that holds the first core in it until let go, and counts its calls.
static unsigned calls;
static bool holding;
static bool letGo;

static int holdFirst(enum NmiType, struct InterruptFrame *) {
    if (__atomic_add_fetch(&calls, 1, __ATOMIC_ACQ_REL) == 1) {
        __atomic_store_n(&holding, true, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&letGo, __ATOMIC_ACQUIRE)) {
            testThreadYield();
        }
    }
    return 1;
}

static struct NmiAction serrAction = {.handler = holdFirst, .name = "hold"};
static bool done[CORES];

static void takeNmi(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    nmiHandle(&cores[threadCore], &frames[threadCore]);
    __atomic_store_n(&done[threadCore], true, __ATOMIC_RELEASE);
}

// Two cores taking a platform NMI at once: the second waits while the first reads the reason and handles it.
TEST(onlyOneCoreAtATimeHandlesTheNmisReason) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    log = (struct Log){.buffer = {.storage = logStorage, .size = sizeof(logStorage)}};
    handlers = (struct NmiHandlers){};
    nmiRegister(&handlers, NMI_SERR, &serrAction, false);
    for (unsigned core = 0; core < CORES; core++) {
        cores[core] = (struct NmiCore){.cpu = core,
                                       .handlers = &handlers,
                                       .uhhuh = RATE_LIMIT_DEFAULT,
                                       .dazed = RATE_LIMIT_DEFAULT,
                                       .tooLong = RATE_LIMIT_DEFAULT,
                                       .showRegisters = showNothing};
        deferredLogInit(&cores[core].log, deferredStorage[core], sizeof(deferredStorage[core]), core, &log);
        frames[core] = (struct InterruptFrame){.rip = 0xffffffff80001000 + core, .vector = 2};
        done[core] = false;
    }
    fakeSystemPortReset();
    // Bit 7: a PCI system error.
    fakeSystemPort.value = 0x80;
    calls = 0;
    holding = false;
    letGo = false;

    struct TestThread *first = testThreadStart(takeNmi, (void *)(uintptr_t)0);
    REQUIRE(first != nullptr);
    TEST_WAIT_FOR(__atomic_load_n(&holding, __ATOMIC_ACQUIRE));
    struct TestThread *second = testThreadStart(takeNmi, (void *)(uintptr_t)1);
    REQUIRE(second != nullptr);
    // Time for the second to reach the port, were it not kept out.
    for (unsigned yields = 0; yields < 1000; yields++) {
        testThreadYield();
    }
    CHECK_EQUAL(__atomic_load_n(&calls, __ATOMIC_ACQUIRE), 1u);
    CHECK(!__atomic_load_n(&done[1], __ATOMIC_ACQUIRE));

    __atomic_store_n(&letGo, true, __ATOMIC_RELEASE);
    REQUIRE(testThreadJoin(first));
    REQUIRE(testThreadJoin(second));
    CHECK_EQUAL(calls, 2u);
}
