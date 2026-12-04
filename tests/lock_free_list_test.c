// The lock-free list (lib/lock_free_list.h): who pushes first, the order taken, and eight Windows threads standing in
// for cores pushing at once while another takes, every node seen exactly once.
#include "lib/lock_free_list.h"
#include "test.h"
#include "thread_helpers.h"

#include <string.h>

TEST(onlyThePushOntoAnEmptyListSaysSo) {
    struct LockFreeList list = {};
    struct LockFreeNode nodes[3];
    CHECK(lockFreePush(&list, &nodes[0]));
    CHECK(!lockFreePush(&list, &nodes[1]));
    CHECK(!lockFreePush(&list, &nodes[2]));
    lockFreeTakeAll(&list);
    CHECK(lockFreeEmpty(&list));
    CHECK(lockFreePush(&list, &nodes[0]));
}

TEST(nodesAreTakenOldestFirst) {
    struct LockFreeList list = {};
    struct LockFreeNode nodes[4];
    for (unsigned index = 0; index < 4; index++) {
        lockFreePush(&list, &nodes[index]);
    }
    struct LockFreeNode *node = lockFreeTakeAll(&list);
    for (unsigned index = 0; index < 4; index++) {
        REQUIRE_EQUAL(node, &nodes[index]);
        node = node->next;
    }
    CHECK_EQUAL(node, nullptr);
    CHECK_EQUAL(lockFreeTakeAll(&list), nullptr);
}

static constexpr unsigned PUSHERS = 8;
static constexpr unsigned PUSHES = 20'000;

static struct LockFreeList shared;
static struct LockFreeNode pushed[PUSHERS][PUSHES];
static uint8_t seen[PUSHERS][PUSHES];
static unsigned pushersDone;
static unsigned firstPushes;

static void push(void *argument) {
    unsigned pusher = (unsigned)(uintptr_t)argument;
    for (unsigned index = 0; index < PUSHES; index++) {
        if (lockFreePush(&shared, &pushed[pusher][index])) {
            __atomic_add_fetch(&firstPushes, 1, __ATOMIC_RELAXED);
        }
    }
    __atomic_add_fetch(&pushersDone, 1, __ATOMIC_RELEASE);
}

// Marks each node taken; a pusher's nodes come in the order it pushed them. Returns the lists taken that held any.
static unsigned takeAndMark(unsigned next[PUSHERS], unsigned *outOfOrder) {
    struct LockFreeNode *node = lockFreeTakeAll(&shared);
    unsigned nonEmpty = node != nullptr;
    for (; node != nullptr; node = node->next) {
        size_t offset = (size_t)(node - &pushed[0][0]);
        unsigned pusher = (unsigned)(offset / PUSHES);
        unsigned index = (unsigned)(offset % PUSHES);
        seen[pusher][index]++;
        *outOfOrder += index != next[pusher];
        next[pusher] = index + 1;
    }
    return nonEmpty;
}

TEST(nodesPushedByManyCoresAtOnceAreEachTakenOnce) {
    shared = (struct LockFreeList){};
    memset(seen, 0, sizeof(seen));
    pushersDone = 0;
    firstPushes = 0;
    struct TestThread *threads[PUSHERS];
    for (unsigned pusher = 0; pusher < PUSHERS; pusher++) {
        threads[pusher] = testThreadStart(push, (void *)(uintptr_t)pusher);
        REQUIRE(threads[pusher] != nullptr);
    }
    unsigned next[PUSHERS] = {};
    unsigned outOfOrder = 0;
    unsigned takes = 0;
    while (__atomic_load_n(&pushersDone, __ATOMIC_ACQUIRE) < PUSHERS) {
        takes += takeAndMark(next, &outOfOrder);
    }
    takes += takeAndMark(next, &outOfOrder);
    for (unsigned pusher = 0; pusher < PUSHERS; pusher++) {
        REQUIRE(testThreadJoin(threads[pusher]));
    }
    unsigned wrong = 0;
    for (unsigned pusher = 0; pusher < PUSHERS; pusher++) {
        for (unsigned index = 0; index < PUSHES; index++) {
            wrong += seen[pusher][index] != 1;
        }
    }
    CHECK_EQUAL(wrong, 0);
    CHECK_EQUAL(outOfOrder, 0);
    // Each list taken holding any had exactly one push that found it empty: the one that would send the interrupt.
    CHECK_EQUAL(firstPushes, takes);
}
