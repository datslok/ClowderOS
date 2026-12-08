// write(2) and writev(2) until files exist (syscall/write.c): the tty's copy loop, which the boot tests drive with a
// sink of their own.
#pragma once

#include "syscall/iovec.h"

#include <stddef.h>
#include <stdint.h>

// Linux's tty chunk (iterate_tty_write): bytes copied in and written this many at a time.
static constexpr size_t TTY_WRITE_CHUNK = 2048;

// Linux's iterate_tty_write: from's bytes to write, TTY_WRITE_CHUNK at a time, a chunk spanning segments. The bytes
// written, or -EFAULT when the first chunk's copy faults; a later chunk's fault ends the write with what went before.
// The ranges are the caller's to check (Linux's vfs_write, import_iovec).
int64_t ttyWriteFromUser(struct UserIterator *from, void (*write)(void *context, const char *text, size_t length),
                         void *context);
