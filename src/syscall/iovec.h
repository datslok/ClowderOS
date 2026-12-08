// Linux's struct iovec and iov_iter (lib/iov_iter.c at v6.12), as far as writes from user memory need them: the
// segments a call such as writev(2) names, copied in and checked whole before a byte moves, then read as one run of
// bytes.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Linux's MAX_RW_COUNT: INT_MAX rounded down to a page, the most one read or write moves.
static constexpr uint64_t WRITE_COUNT_MAX = 0x7ffff000;
// Linux's UIO_MAXIOV, the most segments a call may name, and UIO_FASTIOV, those kept on the kernel stack.
static constexpr uint32_t IOVEC_MAX = 1024;
static constexpr uint32_t IOVEC_FAST = 8;

// struct iovec as user memory holds it.
struct IoVector {
    uint64_t base;
    uint64_t length;
};

// A call's segments: in fast while they fit, else in kmalloc's memory, which iovecRelease gives back.
struct IoVectors {
    struct IoVector fast[IOVEC_FAST];
    struct IoVector *allocated;
};

// Where a copy has come to: the segment it is in, the bytes of it taken, and the bytes left in all.
struct UserIterator {
    const struct IoVector *vector;
    uint64_t offset;
    uint64_t left;
};

// Linux's import_iovec: the count segments at from into vectors, and iterator over them; the bytes they hold, at most
// WRITE_COUNT_MAX, the rest cut off. -EINVAL for more than IOVEC_MAX segments or one longer than a signed size,
// -EFAULT for segments that cannot be read or lie outside user space, -ENOMEM. iovecRelease after, whatever it answers.
int64_t iovecImport(uint64_t from, uint32_t count, struct IoVectors *vectors, struct UserIterator *iterator);
void iovecRelease(struct IoVectors *vectors);

// Linux's copy_from_iter: size bytes, over as many segments as they span, the iterator moved past them; the bytes
// copied, fewer than size at a fault or the end.
size_t iteratorCopyFromUser(struct UserIterator *iterator, void *to, size_t size);
