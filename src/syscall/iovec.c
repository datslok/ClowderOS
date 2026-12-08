#include "syscall/iovec.h"

#include "arch/user_access.h"
#include "lib/errno.h"
#include "mm/slab.h"

// Linux's copy_iovec_from_user, which reads and checks a segment at a time: a bad length before the place the read
// faults is answered first, so the segments read whole are checked before the fault is.
static int copyVectors(struct IoVector *to, uint64_t from, uint32_t count) {
    size_t size = count * sizeof(*to);
    size_t whole = (size - copyFromUser(to, from, size)) / sizeof(*to);
    for (size_t index = 0; index < whole; index++) {
        if ((int64_t)to[index].length < 0) {
            return -EINVAL;
        }
    }
    return whole == count ? 0 : -EFAULT;
}

// Linux's __import_iovec_ubuf: a lone segment is cut to the most a call moves before its range is checked; among
// several (below) each is checked whole first.
static int64_t checkLone(struct IoVector *vector) {
    if (vector->length > WRITE_COUNT_MAX) {
        vector->length = WRITE_COUNT_MAX;
    }
    return userAccessOk(vector->base, vector->length) ? (int64_t)vector->length : -EFAULT;
}

static int64_t checkSeveral(struct IoVector *vectors, uint32_t count) {
    uint64_t total = 0;
    for (uint32_t index = 0; index < count; index++) {
        if (!userAccessOk(vectors[index].base, vectors[index].length)) {
            return -EFAULT;
        }
        if (vectors[index].length > WRITE_COUNT_MAX - total) {
            vectors[index].length = WRITE_COUNT_MAX - total;
        }
        total += vectors[index].length;
    }
    return (int64_t)total;
}

int64_t iovecImport(uint64_t from, uint32_t count, struct IoVectors *vectors, struct UserIterator *iterator) {
    vectors->allocated = nullptr;
    *iterator = (struct UserIterator){};
    if (count == 0) {
        return 0;
    }
    if (count > IOVEC_MAX) {
        return -EINVAL;
    }
    struct IoVector *segments = vectors->fast;
    if (count > IOVEC_FAST) {
        segments = vectors->allocated = kmalloc(count * sizeof(*segments), GFP_KERNEL);
        if (segments == nullptr) {
            return -ENOMEM;
        }
    }
    int error = copyVectors(segments, from, count);
    if (error != 0) {
        return error;
    }
    int64_t total = count == 1 ? checkLone(segments) : checkSeveral(segments, count);
    if (total > 0) {
        *iterator = (struct UserIterator){.vector = segments, .left = (uint64_t)total};
    }
    return total;
}

void iovecRelease(struct IoVectors *vectors) {
    if (vectors->allocated != nullptr) {
        kfree(vectors->allocated);
        vectors->allocated = nullptr;
    }
}

size_t iteratorCopyFromUser(struct UserIterator *iterator, void *to, size_t size) {
    if (size > iterator->left) {
        size = iterator->left;
    }
    size_t copied = 0;
    while (copied < size) {
        uint64_t here = iterator->vector->length - iterator->offset;
        if (here == 0) {
            iterator->vector++;
            iterator->offset = 0;
            continue;
        }
        size_t wanted = here < size - copied ? here : size - copied;
        size_t taken = wanted - copyFromUser((char *)to + copied, iterator->vector->base + iterator->offset, wanted);
        copied += taken;
        iterator->offset += taken;
        iterator->left -= taken;
        if (taken < wanted) {
            break;
        }
    }
    return copied;
}
