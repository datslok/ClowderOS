// The sequence count (arch/seqcount.h): a read across a write is told to retry, one without is not, and a reader on
// another thread racing a writer never keeps a torn copy.
#include "arch/seqcount.h"
#include "test.h"
#include "thread_helpers.h"

#include <stdint.h>

TEST(aReadWithNoWriteNeedsNoRetry) {
    struct SeqCount count = {};
    unsigned sequence = seqReadBegin(&count);
    CHECK(!seqReadRetry(&count, sequence));
}

TEST(aReadAcrossAWriteRetries) {
    struct SeqCount count = {};
    unsigned sequence = seqReadBegin(&count);
    seqWriteBegin(&count);
    CHECK(seqReadRetry(&count, sequence));
    seqWriteEnd(&count);
    CHECK(seqReadRetry(&count, sequence));
    CHECK(!seqReadRetry(&count, seqReadBegin(&count)));
}

// Two words the writer always sets equal, one store at a time.
struct Pair {
    struct SeqCount count;
    uint64_t first;
    uint64_t second;
    bool stop;
};

static constexpr uint64_t PAIR_WRITES = 2'000'000;

static void writePairs(void *argument) {
    struct Pair *pair = argument;
    for (uint64_t value = 1; value <= PAIR_WRITES; value++) {
        seqWriteBegin(&pair->count);
        __atomic_store_n(&pair->first, value, __ATOMIC_RELAXED);
        __atomic_store_n(&pair->second, value, __ATOMIC_RELAXED);
        seqWriteEnd(&pair->count);
    }
    __atomic_store_n(&pair->stop, true, __ATOMIC_RELEASE);
}

TEST(aReaderRacingAWriterNeverKeepsATornCopy) {
    static struct Pair pair;
    pair = (struct Pair){};
    struct TestThread *writer = testThreadStart(writePairs, &pair);
    REQUIRE(writer != nullptr);
    uint64_t torn = 0;
    uint64_t reads = 0;
    while (!__atomic_load_n(&pair.stop, __ATOMIC_ACQUIRE)) {
        unsigned sequence;
        uint64_t first;
        uint64_t second;
        do {
            sequence = seqReadBegin(&pair.count);
            first = __atomic_load_n(&pair.first, __ATOMIC_RELAXED);
            second = __atomic_load_n(&pair.second, __ATOMIC_RELAXED);
        } while (seqReadRetry(&pair.count, sequence));
        torn += first != second;
        reads++;
    }
    REQUIRE(testThreadJoin(writer));
    CHECK_EQUAL(torn, 0ull);
    CHECK(reads > 0);
}
