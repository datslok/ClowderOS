#include "log/buffer.h"

// The header's fields, little-endian: the time at 0, the level at 8, the text's length at 9.
static constexpr size_t HEADER_LEVEL = 8;
static constexpr size_t HEADER_LENGTH = 9;

// Copies byte by byte, wrapping at the end: a record may straddle it. Returns the offset after the bytes.
static size_t putBytes(struct LogBuffer *buffer, size_t offset, const char *bytes, size_t count) {
    for (size_t i = 0; i < count; i++) {
        buffer->storage[offset] = bytes[i];
        offset = offset + 1 == buffer->size ? 0 : offset + 1;
    }
    return offset;
}

static size_t getBytes(const struct LogBuffer *buffer, size_t offset, char *bytes, size_t count) {
    for (size_t i = 0; i < count; i++) {
        bytes[i] = buffer->storage[offset];
        offset = offset + 1 == buffer->size ? 0 : offset + 1;
    }
    return offset;
}

static void encodeHeader(char header[LOG_RECORD_HEADER_SIZE], uint64_t time_ns, uint8_t level, uint16_t length) {
    for (size_t i = 0; i < 8; i++) {
        header[i] = (char)(time_ns >> (8 * i));
    }
    header[HEADER_LEVEL] = (char)level;
    header[HEADER_LENGTH] = (char)length;
    header[HEADER_LENGTH + 1] = (char)(length >> 8);
}

static void decodeHeader(const char header[LOG_RECORD_HEADER_SIZE], struct LogRecord *record) {
    record->time_ns = 0;
    for (size_t i = 0; i < 8; i++) {
        record->time_ns |= (uint64_t)(uint8_t)header[i] << (8 * i);
    }
    record->level = (uint8_t)header[HEADER_LEVEL];
    record->length = (uint16_t)((uint8_t)header[HEADER_LENGTH] | (uint8_t)header[HEADER_LENGTH + 1] << 8);
}

static void dropOldest(struct LogBuffer *buffer) {
    char header[LOG_RECORD_HEADER_SIZE];
    struct LogRecord record;
    size_t textOffset = getBytes(buffer, buffer->firstOffset, header, sizeof(header));
    decodeHeader(header, &record);
    size_t textEnd = textOffset + record.length;
    buffer->firstOffset = textEnd >= buffer->size ? textEnd - buffer->size : textEnd;
    buffer->used -= LOG_RECORD_HEADER_SIZE + record.length;
    buffer->firstSequence++;
}

void logBufferAppend(struct LogBuffer *buffer, uint8_t level, uint64_t time_ns, const char *text, size_t length) {
    if (buffer->size < LOG_RECORD_HEADER_SIZE) {
        return;
    }
    if (length > LOG_LINE_MAX) {
        length = LOG_LINE_MAX;
    }
    if (length > buffer->size - LOG_RECORD_HEADER_SIZE) {
        length = buffer->size - LOG_RECORD_HEADER_SIZE;
    }
    size_t recordSize = LOG_RECORD_HEADER_SIZE + length;
    while (buffer->used + recordSize > buffer->size) {
        dropOldest(buffer);
    }
    char header[LOG_RECORD_HEADER_SIZE];
    encodeHeader(header, time_ns, level, (uint16_t)length);
    buffer->lastOffset = buffer->nextOffset;
    size_t offset = putBytes(buffer, buffer->nextOffset, header, sizeof(header));
    buffer->nextOffset = putBytes(buffer, offset, text, length);
    buffer->used += recordSize;
    buffer->nextSequence++;
}

struct LogCursor logBufferOldest(const struct LogBuffer *buffer) {
    return (struct LogCursor){.sequence = buffer->firstSequence, .offset = buffer->firstOffset};
}

bool logBufferRead(const struct LogBuffer *buffer, struct LogCursor *cursor, struct LogRecord *record,
                   uint64_t *dropped) {
    if (cursor->sequence < buffer->firstSequence) {
        *dropped += buffer->firstSequence - cursor->sequence;
        *cursor = logBufferOldest(buffer);
    }
    if (cursor->sequence >= buffer->nextSequence) {
        return false;
    }
    char header[LOG_RECORD_HEADER_SIZE];
    size_t offset = getBytes(buffer, cursor->offset, header, sizeof(header));
    decodeHeader(header, record);
    record->sequence = cursor->sequence;
    cursor->offset = getBytes(buffer, offset, record->text, record->length);
    cursor->sequence++;
    return true;
}
