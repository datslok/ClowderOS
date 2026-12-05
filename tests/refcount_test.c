// The saturating reference count (lib/refcount.h): the last put alone says so, and every misuse Linux's refcount_t
// catches (a get past the maximum, a get or put of a count at 0) sticks at REFCOUNT_SATURATED, never reaching 0 again;
// eight Windows threads standing in for cores getting and putting at once lose no count.
#include "lib/refcount.h"
#include "test.h"
#include "thread_helpers.h"

#include <limits.h>
#include <string.h>

TEST(onlyTheLastPutSaysItWasTheLast) {
    struct Refcount count;
    refcountInit(&count, 1);
    CHECK_EQUAL(refcountGet(&count), REFCOUNT_HELD);
    CHECK_EQUAL(refcountGet(&count), REFCOUNT_HELD);
    CHECK_EQUAL(refcountPut(&count), REFCOUNT_HELD);
    CHECK_EQUAL(refcountPut(&count), REFCOUNT_HELD);
    CHECK_EQUAL(refcountPut(&count), REFCOUNT_LAST);
    CHECK_EQUAL(count.refs, 0);
}

TEST(aGetPastTheMaximumSaturates) {
    struct Refcount count;
    refcountInit(&count, INT_MAX);
    CHECK_EQUAL(refcountGet(&count), REFCOUNT_OVERFLOWED);
    CHECK_EQUAL(count.refs, REFCOUNT_SATURATED);
}

TEST(aGetOfACountAtZeroIsAUseAfterFreeAndSaturates) {
    struct Refcount count;
    refcountInit(&count, 0);
    CHECK_EQUAL(refcountGet(&count), REFCOUNT_ADD_ON_ZERO);
    CHECK_EQUAL(count.refs, REFCOUNT_SATURATED);
}

TEST(aPutOfACountAtZeroIsAnUnderflowAndSaturates) {
    struct Refcount count;
    refcountInit(&count, 0);
    CHECK_EQUAL(refcountPut(&count), REFCOUNT_UNDERFLOW);
    CHECK_EQUAL(count.refs, REFCOUNT_SATURATED);
}

// However many puts follow, as Linux's: the object leaks rather than being freed while someone may hold it.
TEST(aSaturatedCountNeverReachesZero) {
    struct Refcount count;
    refcountInit(&count, INT_MAX);
    refcountGet(&count);
    for (unsigned put = 0; put < 1000; put++) {
        CHECK(refcountPut(&count) != REFCOUNT_LAST);
    }
    CHECK_EQUAL(count.refs, REFCOUNT_SATURATED);
    CHECK_EQUAL(refcountGet(&count), REFCOUNT_OVERFLOWED);
    CHECK_EQUAL(count.refs, REFCOUNT_SATURATED);
}

// Linux's words for each misuse, from lib/refcount.c's refcount_warn_saturate.
TEST(eachMisuseIsNamedAsLinuxNamesIt) {
    CHECK(strcmp(refcountProblem(REFCOUNT_OVERFLOWED), "saturated; leaking memory") == 0);
    CHECK(strcmp(refcountProblem(REFCOUNT_ADD_ON_ZERO), "addition on 0; use-after-free") == 0);
    CHECK(strcmp(refcountProblem(REFCOUNT_UNDERFLOW), "underflow; use-after-free") == 0);
}

static constexpr unsigned GETTERS = 8;
static constexpr unsigned ROUNDS = 100'000;
static struct Refcount shared;

static void getAndPut(void *) {
    for (unsigned round = 0; round < ROUNDS; round++) {
        refcountGet(&shared);
        refcountPut(&shared);
    }
}

TEST(manyCoresGettingAndPuttingAtOnceLoseNoCount) {
    refcountInit(&shared, 1);
    struct TestThread *threads[GETTERS];
    for (unsigned index = 0; index < GETTERS; index++) {
        threads[index] = testThreadStart(getAndPut, nullptr);
        REQUIRE(threads[index] != nullptr);
    }
    for (unsigned index = 0; index < GETTERS; index++) {
        REQUIRE(testThreadJoin(threads[index]));
    }
    CHECK_EQUAL(shared.refs, 1);
    CHECK_EQUAL(refcountPut(&shared), REFCOUNT_LAST);
}
