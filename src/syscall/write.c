// write(2) by its man page, as Linux v6.12's fs/read_write.c (ksys_write, vfs_write) and drivers/tty/tty_io.c
// (iterate_tty_write) write to the console; files and their table replace the fixed fds when they exist.
#include "syscall/write.h"

#include "arch/user_access.h"
#include "lib/errno.h"
#include "log/log.h"
#include "syscall/handlers.h"

// The chunk is on the kernel stack (2 KiB of 16): Linux keeps one a tty, under the tty's write lock, which waits for
// a sleeping lock here. Until then two threads' writes may interleave a chunk at a time, never inside one. Linux also
// stops between chunks for a signal; that check joins with signals.
int64_t ttyWriteFromUser(uint64_t buffer, size_t count, void (*write)(void *context, const char *text, size_t length),
                         void *context) {
    char chunk[TTY_WRITE_CHUNK];
    int64_t written = 0;
    while (count > 0) {
        size_t size = count < sizeof(chunk) ? count : sizeof(chunk);
        if (copyFromUser(chunk, buffer, size) != 0) {
            return written != 0 ? written : -EFAULT;
        }
        write(context, chunk, size);
        written += (int64_t)size;
        buffer += size;
        count -= size;
    }
    return written;
}

// Linux's init gets /dev/console as fds 0, 1 and 2, one open read-write dup'd twice (console_on_rootfs): each writes.
static constexpr unsigned CONSOLE_FDS = 3;

static void toConsole(void *context, const char *text, size_t length) {
    logWriteText(context, text, length);
}

// The fd is Linux's unsigned int: the register's high half is ignored. A closed fd is -EBADF before the buffer is
// looked at; a range not all in user space is -EFAULT before a byte is written.
int64_t sysWrite(struct InterruptFrame *frame) {
    unsigned fd = (unsigned)syscallArgument(frame, 0);
    uint64_t buffer = syscallArgument(frame, 1);
    uint64_t count = syscallArgument(frame, 2);
    if (fd >= CONSOLE_FDS) {
        return -EBADF;
    }
    if (!userAccessOk(buffer, count)) {
        return -EFAULT;
    }
    if (count > WRITE_COUNT_MAX) {
        count = WRITE_COUNT_MAX;
    }
    return ttyWriteFromUser(buffer, count, toConsole, &kernelLog);
}
