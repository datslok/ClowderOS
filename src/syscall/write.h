// write(2) until files exist (syscall/write.c): its limits, and the tty's copy loop the boot tests drive with a
// sink of their own.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Linux's MAX_RW_COUNT: INT_MAX rounded down to a page, the most one read or write moves.
static constexpr uint64_t WRITE_COUNT_MAX = 0x7ffff000;

// Linux's tty chunk (iterate_tty_write): bytes copied in and written this many at a time.
static constexpr size_t TTY_WRITE_CHUNK = 2048;

// Linux's iterate_tty_write: count bytes of user memory at buffer to write, TTY_WRITE_CHUNK at a time. The bytes
// written, or -EFAULT when the first chunk's copy faults; a later chunk's fault ends the write with what went before.
// The range is the caller's to check (Linux's vfs_write).
int64_t ttyWriteFromUser(uint64_t buffer, size_t count, void (*write)(void *context, const char *text, size_t length),
                         void *context);
