// The hackbench stress test's own parts (sched/stress.h) on one core, its threads run for real as thread_test.c's:
// the workers' count and arguments, a whole run's messages each arriving once and in order, the mailbox's sleeps on
// both sides, and the check catching a message lost, doubled or out of order.
#include "fake_core.h"
#include "sched/stress.h"
#include "test.h"

static struct FakeCore core;
static struct Stress stress;

static void runAll(void) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    for (unsigned index = 0; index < stressWorkerCount(&stress); index++) {
        struct Thread *thread = threadMake(&core.queue, stressWork, &stress.workers[index], "stress");
        REQUIRE(thread != nullptr);
        runQueueAdd(&core.queue, thread);
    }
    for (unsigned turn = 0; turn < 100'000 && !stressDone(&stress); turn++) {
        threadYield();
    }
}

TEST(eachGroupHasItsSendersAndReceivers) {
    stressInit(&stress, 3, 2, 1);
    REQUIRE_EQUAL(stressWorkerCount(&stress), 12u);
    unsigned senders = 0;
    for (unsigned index = 0; index < 12; index++) {
        const struct StressWorker *worker = &stress.workers[index];
        CHECK_EQUAL(worker->stress, &stress);
        CHECK(worker->group < 3 && worker->index < 2);
        senders += worker->sender;
    }
    CHECK_EQUAL(senders, 6u);
}

TEST(theSizesAreCappedAtTheMaxima) {
    stressInit(&stress, 100, 100, 1);
    CHECK_EQUAL(stress.groups, STRESS_GROUPS_MAX);
    CHECK_EQUAL(stress.pairs, STRESS_PAIRS_MAX);
    CHECK_EQUAL(stressWorkerCount(&stress), STRESS_WORKERS_MAX);
}

// More messages than a mailbox holds, so every sender sleeps on a full box and every receiver on an empty one.
TEST(aRunOnOneCoreDeliversEveryMessageOnceAndInOrder) {
    stressInit(&stress, 2, 3, 3 * STRESS_MAILBOX_SLOTS);
    runAll();
    REQUIRE(stressDone(&stress));
    CHECK_EQUAL(stressWrong(&stress), 0u);
    for (unsigned group = 0; group < 2; group++) {
        for (unsigned receiver = 0; receiver < 3; receiver++) {
            CHECK_EQUAL(stress.received[group][receiver].count, 3 * 3 * STRESS_MAILBOX_SLOTS);
        }
    }
    CHECK_EQUAL(stress.cores, 1ull);
    CHECK(runQueueOnlyIdle(&core.queue));
}

static bool waiterSawDone;

static void waitForEnd(void *) {
    waitEvent(&stress.ended, stressDone(&stress));
    waiterSawDone = stressDone(&stress);
}

// A thread sleeping on ended until all are done is woken by the last.
TEST(aThreadWaitingForTheEndIsWokenByTheLastWorker) {
    stressInit(&stress, 1, 2, 2 * STRESS_MAILBOX_SLOTS);
    waiterSawDone = false;
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct Thread *waiter = threadMake(&core.queue, waitForEnd, nullptr, "waiter");
    REQUIRE(waiter != nullptr);
    runQueueAdd(&core.queue, waiter);
    REQUIRE(waitQueueActive(&stress.ended));
    for (unsigned index = 0; index < stressWorkerCount(&stress); index++) {
        struct Thread *thread = threadMake(&core.queue, stressWork, &stress.workers[index], "stress");
        REQUIRE(thread != nullptr);
        runQueueAdd(&core.queue, thread);
    }
    for (unsigned turn = 0; turn < 100'000 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
    CHECK(waiterSawDone);
    CHECK(runQueueOnlyIdle(&core.queue));
}

// Group 0's receiver 0 alone run on a mailbox filled by hand with messages, so its check meets what no real sender
// sends.
static void receiveFilled(const uint64_t *messages, unsigned count) {
    stressInit(&stress, 1, 2, 1);
    struct StressMailbox *box = &stress.mailboxes[0][0];
    for (unsigned index = 0; index < count; index++) {
        box->slots[index] = messages[index];
    }
    box->count = count;
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct Thread *thread = threadMake(&core.queue, stressWork, &stress.workers[1], "receiver");
    REQUIRE(thread != nullptr);
    REQUIRE(!stress.workers[1].sender && stress.workers[1].group == 0 && stress.workers[1].index == 0);
    runQueueAdd(&core.queue, thread);
}

TEST(aSendersMessagesOutOfOrderAreCaught) {
    receiveFilled((const uint64_t[]){stressMessage(1, 0), stressMessage(0, 0)}, 2);
    CHECK(!stress.received[0][0].outOfOrder);
    CHECK_EQUAL(stress.received[0][0].count, 2u);
    receiveFilled((const uint64_t[]){stressMessage(0, 1), stressMessage(1, 0)}, 2);
    CHECK(stress.received[0][0].outOfOrder);
    receiveFilled((const uint64_t[]){stressMessage(0, 0), stressMessage(2, 0)}, 2);
    CHECK(stress.received[0][0].outOfOrder);
}

TEST(nothingReceivedLeavesEveryReceiverWrong) {
    stressInit(&stress, 2, 3, 1);
    CHECK_EQUAL(stressWrong(&stress), 6u);
}

TEST(aMessageLostDoubledOrOutOfOrderIsCaught) {
    stressInit(&stress, 1, 2, 4);
    runAll();
    REQUIRE_EQUAL(stressWrong(&stress), 0u);
    stress.received[0][0].next[1]--;
    CHECK_EQUAL(stressWrong(&stress), 1u);
    stress.received[0][0].next[1]++;
    stress.received[0][1].count++;
    CHECK_EQUAL(stressWrong(&stress), 1u);
    stress.received[0][1].count--;
    stress.received[0][1].outOfOrder = true;
    CHECK_EQUAL(stressWrong(&stress), 1u);
}
