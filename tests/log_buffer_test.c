#include <string.h>

#include "log/buffer.h"
#include "test.h"

// Each record takes LOG_RECORD_HEADER_SIZE bytes plus its text, so small storage shows dropping and wrapping.
static char storage[64];

static struct LogBuffer emptyBuffer(size_t size) {
    memset(storage, '#', sizeof(storage));
    return (struct LogBuffer){.storage = storage, .size = size};
}

static void append(struct LogBuffer *buffer, const char *text) {
    logBufferAppend(buffer, 6, 0, text, strlen(text));
}

// The record's text as a string, to compare whole.
static const char *textOf(const struct LogRecord *record) {
    static char text[LOG_LINE_MAX + 1];
    memcpy(text, record->text, record->length);
    text[record->length] = '\0';
    return text;
}

TEST(recordsReadBackInOrderWithTheirLevelAndTime) {
    struct LogBuffer buffer = emptyBuffer(sizeof(storage));
    logBufferAppend(&buffer, 3, 1000, "first", 5);
    logBufferAppend(&buffer, 7, 0xFFFFFFFFFFFFull, "second", 6);
    struct LogCursor cursor = logBufferOldest(&buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(record.sequence, (uint64_t)0);
    CHECK_EQUAL(record.level, 3);
    CHECK_EQUAL(record.time_ns, (uint64_t)1000);
    CHECK_EQUAL(textOf(&record), "first");
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(record.sequence, (uint64_t)1);
    CHECK_EQUAL(record.level, 7);
    CHECK_EQUAL(record.time_ns, (uint64_t)0xFFFFFFFFFFFFull);
    CHECK_EQUAL(textOf(&record), "second");
    CHECK_EQUAL(logBufferRead(&buffer, &cursor, &record, &dropped), false);
    CHECK_EQUAL(dropped, (uint64_t)0);
}

TEST(anEmptyBufferHasNothingToRead) {
    struct LogBuffer buffer = emptyBuffer(sizeof(storage));
    struct LogCursor cursor = logBufferOldest(&buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    CHECK_EQUAL(logBufferRead(&buffer, &cursor, &record, &dropped), false);
}

// A cursor at the end sees records appended after it, as a console sees new lines.
TEST(aCursorAtTheEndSeesLaterRecords) {
    struct LogBuffer buffer = emptyBuffer(sizeof(storage));
    struct LogCursor cursor = logBufferOldest(&buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    append(&buffer, "a");
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(logBufferRead(&buffer, &cursor, &record, &dropped), false);
    append(&buffer, "b");
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(textOf(&record), "b");
}

// Full, the oldest records go to make room, as Linux's ring buffer; what is kept is the newest, in order.
TEST(theOldestRecordsGoWhenTheBufferIsFull) {
    struct LogBuffer buffer = emptyBuffer(sizeof(storage));
    const char *texts[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine"};
    for (size_t i = 0; i < 10; i++) {
        logBufferAppend(&buffer, 6, 1000 + i, texts[i], strlen(texts[i]));
    }
    struct LogCursor cursor = logBufferOldest(&buffer);
    CHECK(cursor.sequence > 0);
    struct LogRecord record;
    uint64_t dropped = 0;
    uint64_t expected = cursor.sequence;
    size_t used = 0;
    while (logBufferRead(&buffer, &cursor, &record, &dropped)) {
        CHECK_EQUAL(record.sequence, expected);
        CHECK_EQUAL(textOf(&record), texts[expected]);
        CHECK_EQUAL(record.time_ns, 1000 + expected);
        used += LOG_RECORD_HEADER_SIZE + record.length;
        expected++;
    }
    CHECK_EQUAL(expected, (uint64_t)10);
    CHECK(used <= sizeof(storage));
    CHECK_EQUAL(dropped, (uint64_t)0);
}

// Records of every length wrap past the storage's end and still read back whole; nothing is written outside it.
TEST(recordsWrapPastTheEndWhole) {
    char outside[sizeof(storage) + 2];
    memset(outside, '#', sizeof(outside));
    struct LogBuffer buffer = {.storage = outside + 1, .size = sizeof(storage)};
    char text[40];
    for (size_t round = 0; round < 50; round++) {
        size_t length = round % 30;
        memset(text, 'a' + (int)(round % 26), length);
        logBufferAppend(&buffer, 6, round, text, length);
        struct LogCursor cursor = {.sequence = buffer.nextSequence - 1, .offset = buffer.lastOffset};
        struct LogRecord record;
        uint64_t dropped = 0;
        REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
        CHECK_EQUAL(record.length, (uint16_t)length);
        CHECK_EQUAL(record.time_ns, (uint64_t)round);
        CHECK_EQUAL(memcmp(record.text, text, length), 0);
    }
    CHECK_EQUAL(outside[0], '#');
    CHECK_EQUAL(outside[sizeof(outside) - 1], '#');
}

// A cursor whose record was dropped jumps to the oldest kept and counts the records it missed, so a console can say
// so, as Linux's "** N printk messages dropped **".
TEST(aCursorLeftBehindJumpsAheadAndCountsWhatItMissed) {
    struct LogBuffer buffer = emptyBuffer(sizeof(storage));
    struct LogCursor cursor = logBufferOldest(&buffer);
    for (size_t i = 0; i < 20; i++) {
        append(&buffer, "line");
    }
    uint64_t oldest = logBufferOldest(&buffer).sequence;
    struct LogRecord record;
    uint64_t dropped = 0;
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(dropped, oldest);
    CHECK_EQUAL(record.sequence, oldest);
}

// A record one byte too many for what is left drops the oldest, rather than writing over its first byte.
TEST(aRecordOneByteTooBigDropsTheOldest) {
    struct LogBuffer buffer = emptyBuffer(32);
    logBufferAppend(&buffer, 6, 0xABCDEF, "abc", 3);
    size_t left = 32 - (LOG_RECORD_HEADER_SIZE + 3);
    logBufferAppend(&buffer, 6, 7, "12345678", left + 1 - LOG_RECORD_HEADER_SIZE);
    struct LogCursor cursor = logBufferOldest(&buffer);
    CHECK_EQUAL(cursor.sequence, (uint64_t)1);
    struct LogRecord record;
    uint64_t dropped = 0;
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(textOf(&record), "12345678");
}

// A record larger than the whole buffer keeps what fits, the rest of the buffer cleared for it.
TEST(aRecordLargerThanTheBufferIsCut) {
    struct LogBuffer buffer = emptyBuffer(32);
    append(&buffer, "old");
    append(&buffer, "0123456789012345678901234567890123456789");
    struct LogCursor cursor = logBufferOldest(&buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(record.sequence, (uint64_t)1);
    CHECK_EQUAL(record.length, (uint16_t)(32 - LOG_RECORD_HEADER_SIZE));
    CHECK_EQUAL(memcmp(record.text, "0123456789", 10), 0);
    CHECK_EQUAL(logBufferRead(&buffer, &cursor, &record, &dropped), false);
}

// A record's text is at most LOG_LINE_MAX bytes, so a reader's record always holds it.
TEST(aRecordIsNeverLongerThanALine) {
    static char big[4096];
    static char text[LOG_LINE_MAX + 100];
    memset(text, 'x', sizeof(text));
    struct LogBuffer buffer = {.storage = big, .size = sizeof(big)};
    logBufferAppend(&buffer, 6, 0, text, sizeof(text));
    struct LogCursor cursor = logBufferOldest(&buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(record.length, (uint16_t)LOG_LINE_MAX);
}

TEST(anEmptyTextIsARecordToo) {
    struct LogBuffer buffer = emptyBuffer(sizeof(storage));
    logBufferAppend(&buffer, 6, 0, "", 0);
    struct LogCursor cursor = logBufferOldest(&buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    REQUIRE(logBufferRead(&buffer, &cursor, &record, &dropped));
    CHECK_EQUAL(record.length, (uint16_t)0);
}
