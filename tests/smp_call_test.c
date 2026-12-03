// A function run on other cores, waited for (smp/call.h), as Linux's smp_call_function_many. First on one thread,
// where a send only marks the core's interrupt and the waiting core's relax answers the cores in turn; then on real
// threads, every core calling every other at once.
#include "lib/bitmap.h"
#include "smp/call.h"
#include "test.h"
#include "thread_helpers.h"

#include <string.h>

// Room for 70 cores, past one bitmap word.
static constexpr unsigned MOST = 70;
static constexpr size_t WORDS = (MOST + BITMAP_WORD_BITS - 1) / BITMAP_WORD_BITS;

static struct SmpCalls calls;
static struct SmpCallRequest requests[MOST];
static uint64_t words[2 * MOST * WORDS];
static uint64_t online[WORDS];
static uint64_t chosen[WORDS];
static uint32_t apicIds[MOST];
// Each core's interrupt waiting, the sends to it, the calls it ran; a core relax takes offline instead of answering.
static bool interrupt[MOST];
static unsigned sends[MOST];
static unsigned ran[MOST];
static unsigned ranOther[MOST];
static int goesOffline;

static unsigned coreOf(uint32_t apicId) {
    return apicId / 2;
}

static void send(uint32_t apicId) {
    sends[coreOf(apicId)]++;
    interrupt[coreOf(apicId)] = true;
}

// The core whose interrupt relax is answering: each run counts on it.
static unsigned runningCore;
static void countOnRunning(void *) {
    ran[runningCore]++;
}

static void setUp(unsigned possible) {
    memset(words, 0, sizeof(words));
    memset(online, 0, sizeof(online));
    memset(chosen, 0, sizeof(chosen));
    memset(interrupt, 0, sizeof(interrupt));
    memset(sends, 0, sizeof(sends));
    memset(ran, 0, sizeof(ran));
    memset(ranOther, 0, sizeof(ranOther));
    goesOffline = -1;
    for (unsigned core = 0; core < possible; core++) {
        bitmapSet(online, core);
        bitmapSet(chosen, core);
        apicIds[core] = 2 * core;
    }
    calls = (struct SmpCalls){.online = online, .apicIds = apicIds, .possible = possible};
    smpCallInit(&calls, requests, words);
}

// Which core runs the call is the one whose interrupt relax answers: countRun is told nothing, so each answer is
// counted by the inbox it came from.
static void callFrom(unsigned self) {
    smpCallMany(&calls, self, chosen, countOnRunning, nullptr);
}

static void answerCounting(unsigned core) {
    runningCore = core;
    smpCallAnswer(&calls, core);
}

static void relaxCounting(void) {
    for (unsigned core = 0; core < calls.possible; core++) {
        if (!interrupt[core]) {
            continue;
        }
        interrupt[core] = false;
        if ((int)core == goesOffline) {
            bitmapClear(online, core);
        } else {
            answerCounting(core);
        }
        return;
    }
}

static const struct SmpCallOps COUNTING_OPS = {.send = send, .relax = relaxCounting};

TEST(aCallRunsOnceOnEveryOtherOnlineCoreBeforeItReturns) {
    setUp(4);
    calls.ops = &COUNTING_OPS;
    callFrom(1);
    CHECK_EQUAL(ran[0], 1u);
    CHECK_EQUAL(ran[1], 0u);
    CHECK_EQUAL(ran[2], 1u);
    CHECK_EQUAL(ran[3], 1u);
    CHECK_EQUAL(sends[0], 1u);
    CHECK_EQUAL(sends[1], 0u);
    CHECK_EQUAL(sends[2], 1u);
}

// Only the cores asked for, and only those online: a core offline is neither sent to nor waited for.
TEST(aCallGoesOnlyToTheOnlineCoresAskedFor) {
    setUp(4);
    calls.ops = &COUNTING_OPS;
    bitmapClear(chosen, 2);
    bitmapClear(online, 3);
    callFrom(0);
    CHECK_EQUAL(ran[1], 1u);
    CHECK_EQUAL(ran[2], 0u);
    CHECK_EQUAL(ran[3], 0u);
    CHECK_EQUAL(sends[2], 0u);
    CHECK_EQUAL(sends[3], 0u);
}

// A core stopped by a panic while the call waits for it ends the wait, as it never answers.
TEST(aCoreGoingOfflineWhileWaitedForEndsTheWait) {
    setUp(4);
    calls.ops = &COUNTING_OPS;
    goesOffline = 2;
    callFrom(0);
    CHECK_EQUAL(ran[1], 1u);
    CHECK_EQUAL(ran[2], 0u);
    CHECK_EQUAL(ran[3], 1u);
}

// A core whose inbox word already holds another sender's call has its interrupt coming: no second send, and its
// answer runs both calls.
static void countOther(void *argument) {
    ranOther[(uintptr_t)argument]++;
}

TEST(aCoreWithACallWaitingIsNotSentAgainAndRunsBoth) {
    setUp(4);
    calls.ops = &COUNTING_OPS;
    requests[3] = (struct SmpCallRequest){.run = countOther, .argument = (void *)2, .waiting = requests[3].waiting};
    bitmapSet(requests[3].waiting, 2);
    calls.inboxes[2] = 1ull << 3; // core 2's inbox: one word a core for 4 cores
    interrupt[2] = true;
    callFrom(0);
    CHECK_EQUAL(sends[2], 0u);
    CHECK_EQUAL(sends[1], 1u);
    CHECK_EQUAL(ran[2], 1u);
    CHECK_EQUAL(ranOther[2], 1u);
    CHECK(!bitmapTest(requests[3].waiting, 2));
}

// Past 64 cores: senders and targets in the second word too.
TEST(aCallReachesCoresPastTheFirstWord) {
    setUp(MOST);
    calls.ops = &COUNTING_OPS;
    callFrom(66);
    unsigned total = 0;
    for (unsigned core = 0; core < MOST; core++) {
        total += ran[core];
    }
    CHECK_EQUAL(total, MOST - 1);
    CHECK_EQUAL(ran[66], 0u);
    CHECK_EQUAL(ran[69], 1u);
    CHECK_EQUAL(ran[0], 1u);
    callFrom(3);
    CHECK_EQUAL(ran[66], 1u);
    CHECK_EQUAL(ran[3], 1u);
}

// On threads: each core calls every other ROUNDS times while answering its own interrupt, as a core with interrupts on
// would; every call is run on every other core, none twice, and nobody waits for ever.
static constexpr unsigned CORES = 8;
static constexpr unsigned ROUNDS = 2'000;
static bool threadInterrupt[CORES];
static unsigned threadRan[CORES];
static unsigned finished;
static thread_local unsigned threadCore;

static void threadSend(uint32_t apicId) {
    __atomic_store_n(&threadInterrupt[coreOf(apicId)], true, __ATOMIC_RELEASE);
}

static void answerIfAsked(void) {
    if (__atomic_exchange_n(&threadInterrupt[threadCore], false, __ATOMIC_ACQUIRE)) {
        smpCallAnswer(&calls, threadCore);
    }
}

static void threadRelax(void) {
    answerIfAsked();
    testThreadYield();
}

static const struct SmpCallOps THREAD_OPS = {.send = threadSend, .relax = threadRelax};

static void countHere(void *) {
    __atomic_add_fetch(&threadRan[threadCore], 1, __ATOMIC_RELAXED);
}

static void callAndAnswer(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned round = 0; round < ROUNDS; round++) {
        smpCallMany(&calls, threadCore, online, countHere, nullptr);
        answerIfAsked();
    }
    __atomic_add_fetch(&finished, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&finished, __ATOMIC_ACQUIRE) < CORES) {
        threadRelax();
    }
}

TEST(everyCoreCallingEveryOtherAtOnceRunsEachCallOnce) {
    setUp(CORES);
    calls.ops = &THREAD_OPS;
    memset(threadInterrupt, 0, sizeof(threadInterrupt));
    memset(threadRan, 0, sizeof(threadRan));
    finished = 0;
    struct TestThread *threads[CORES];
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE((threads[core] = testThreadStart(callAndAnswer, (void *)(uintptr_t)core)) != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
    for (unsigned core = 0; core < CORES; core++) {
        CHECK_EQUAL(threadRan[core], (CORES - 1) * ROUNDS);
    }
}
