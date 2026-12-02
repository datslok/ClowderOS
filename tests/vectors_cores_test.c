// Vectors taken by many cores at once (irq/vectors.h), on real Windows threads standing in for them: the maps under
// one lock, as Linux's vector_lock.
#include "arch/spinlock.h"
#include "irq/vectors.h"
#include "test.h"
#include "thread_helpers.h"

static constexpr unsigned CORES = 8;
static constexpr unsigned TAKEN_A_CORE = 20;
static constexpr unsigned ROUNDS = 200;

static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

// Every core's map, each level line's vector taken in all of them.
static struct VectorMap maps[CORES];
static unsigned owner[IDT_VECTORS];
static unsigned doubles;
static unsigned refused;

static void takeAndGive(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    int taken[TAKEN_A_CORE];
    for (unsigned round = 0; round < ROUNDS; round++) {
        for (unsigned index = 0; index < TAKEN_A_CORE; index++) {
            taken[index] = vectorTake(maps, CORES);
            if (taken[index] < 0) {
                __atomic_add_fetch(&refused, 1, __ATOMIC_RELAXED);
                continue;
            }
            unsigned none = 0;
            if (!__atomic_compare_exchange_n(&owner[taken[index]], &none, threadCore + 1, false, __ATOMIC_RELAXED,
                                             __ATOMIC_RELAXED)) {
                __atomic_add_fetch(&doubles, 1, __ATOMIC_RELAXED);
            }
        }
        for (unsigned index = 0; index < TAKEN_A_CORE; index++) {
            if (taken[index] >= 0) {
                __atomic_store_n(&owner[taken[index]], 0, __ATOMIC_RELAXED);
                vectorGive(maps, CORES, (unsigned)taken[index]);
            }
        }
    }
}

// 8 cores taking 20 vectors each, 160 of the 202 a device may have: none is handed to two, none refused.
TEST(coresTakingVectorsAtOnceNeverShareOne) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    struct TestThread *threads[CORES];
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE((threads[core] = testThreadStart(takeAndGive, (void *)(uintptr_t)core)) != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
    CHECK_EQUAL(doubles, 0u);
    CHECK_EQUAL(refused, 0u);
    for (unsigned core = 0; core < CORES; core++) {
        for (unsigned word = 0; word < IDT_VECTORS / 32; word++) {
            CHECK_EQUAL(maps[core].words[word], 0u);
        }
    }
}
