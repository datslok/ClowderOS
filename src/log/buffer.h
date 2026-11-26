// The log's ring of records, as Linux's printk buffer: every line is kept with its level and time, whatever is
// printed, and the oldest go when it is full. Readers keep their own cursor, so a console added later replays the
// whole boot (docs/research/LOGGING.md). On storage the caller gives, so tests use small ones.
#pragma once

#include <stddef.h>
#include <stdint.h>

// The longest line, in bytes: Linux's limit (LOG_LINE_MAX, 1024 less its header) rounded up.
static constexpr size_t LOG_LINE_MAX = 1024;
// A record's bytes before its text: the time (8), the level (1), the text's length (2).
static constexpr size_t LOG_RECORD_HEADER_SIZE = 11;

struct LogRecord {
    uint64_t sequence; // counts every record ever written, from 0
    uint64_t time_ns;
    uint8_t level;
    uint16_t length;
    char text[LOG_LINE_MAX];
};

// Where a reader is: the next record's sequence and, once it is in the buffer, its offset.
struct LogCursor {
    uint64_t sequence;
    size_t offset;
};

// Records sit end to end from firstOffset, wrapping at size; nextSequence - firstSequence are held.
struct LogBuffer {
    char *storage;
    size_t size;
    uint64_t firstSequence;
    size_t firstOffset;
    uint64_t nextSequence;
    size_t nextOffset;
    size_t lastOffset; // the newest record's
    size_t used;
};

// Appends a record, dropping the oldest until it fits; text past LOG_LINE_MAX, or past what the whole buffer holds,
// is cut. Costs the record's length, plus a header read for each record dropped.
void logBufferAppend(struct LogBuffer *buffer, uint8_t level, uint64_t time_ns, const char *text, size_t length);

// A cursor at the oldest record held.
struct LogCursor logBufferOldest(const struct LogBuffer *buffer);

// Reads the record at cursor into record and moves past it; false when there is none yet. A cursor whose record was
// dropped first jumps to the oldest kept, adding the records it missed to *dropped.
bool logBufferRead(const struct LogBuffer *buffer, struct LogCursor *cursor, struct LogRecord *record,
                   uint64_t *dropped);
