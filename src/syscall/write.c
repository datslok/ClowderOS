// write(2) and writev(2) by their man pages, as Linux v6.12's fs/read_write.c (ksys_write, vfs_write, vfs_writev) and
// drivers/tty/tty_io.c (iterate_tty_write) write to the console; files and their table replace the fixed fds when
// they exist.
#include "syscall/write.h"

#include "arch/user_access.h"
#include "lib/errno.h"
#include "log/log.h"
#include "syscall/handlers.h"

// The chunk is on the kernel stack (2 KiB of 16): Linux keeps one a tty, under the tty's write lock, which waits for
// a sleeping lock here. Until then two threads' writes may interleave a chunk at a time, never inside one. Linux also
// stops between chunks for a signal; that check joins with signals.
int64_t ttyWriteFromUser(struct UserIterator *from, void (*write)(void *context, const char *text, size_t length),
                         void *context) {
    char chunk[TTY_WRITE_CHUNK];
    int64_t written = 0;
    while (from->left > 0) {
        size_t size = from->left < sizeof(chunk) ? from->left : sizeof(chunk);
        if (iteratorCopyFromUser(from, chunk, size) != size) {
            return written != 0 ? written : -EFAULT;
        }
        write(context, chunk, size);
        written += (int64_t)size;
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
    struct IoVector buffer = {.base = syscallArgument(frame, 1), .length = syscallArgument(frame, 2)};
    if (fd >= CONSOLE_FDS) {
        return -EBADF;
    }
    if (!userAccessOk(buffer.base, buffer.length)) {
        return -EFAULT;
    }
    if (buffer.length > WRITE_COUNT_MAX) {
        buffer.length = WRITE_COUNT_MAX;
    }
    struct UserIterator from = {.vector = &buffer, .left = buffer.length};
    return ttyWriteFromUser(&from, toConsole, &kernelLog);
}

// The fd as write's, though Linux declares it long; the count loses its high half too, on its way to import_iovec's
// unsigned: 2^32 segments are none, and 0.
int64_t sysWritev(struct InterruptFrame *frame) {
    if ((unsigned)syscallArgument(frame, 0) >= CONSOLE_FDS) {
        return -EBADF;
    }
    struct IoVectors vectors;
    struct UserIterator from;
    int64_t result = iovecImport(syscallArgument(frame, 1), (uint32_t)syscallArgument(frame, 2), &vectors, &from);
    if (result > 0) {
        result = ttyWriteFromUser(&from, toConsole, &kernelLog);
    }
    iovecRelease(&vectors);
    return result;
}
