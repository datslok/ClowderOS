#include "syscall/getrandom.h"

#include "arch/user_access.h"
#include "lib/errno.h"
#include "lib/random.h"
#include "syscall/handlers.h"
#include "syscall/iovec.h"

// ChaCha20's stream under key to user memory, a block at a time; the bytes copied, fewer than size at a fault.
static uint64_t copyStream(const uint8_t key[CHACHA20_KEY_SIZE], uint64_t to, uint64_t size) {
    static constexpr uint8_t NONCE[CHACHA20_NONCE_SIZE] = {};
    uint8_t block[CHACHA20_BLOCK_SIZE];
    uint64_t copied = 0;
    // The counter cannot wrap: WRITE_COUNT_MAX is under 2^25 blocks.
    for (uint32_t counter = 0; copied < size; counter++) {
        chacha20Block(key, counter, NONCE, block);
        size_t wanted = size - copied < sizeof(block) ? size - copied : sizeof(block);
        size_t left = copyToUser(to + copied, block, wanted);
        copied += wanted - left;
        if (left != 0) {
            break;
        }
    }
    randomErase(block, sizeof(block));
    return copied;
}

// Linux's get_random_bytes_user: the core's generator gives one key, so interrupts are off for that alone however much
// is asked for; up to a key's size the key is the answer, past it the call's own stream under it. Linux also stops at
// a page's end for a signal; that check joins with signals.
static int64_t randomToUser(uint64_t to, uint64_t size) {
    uint8_t key[CHACHA20_KEY_SIZE];
    getrandomKey(key);
    uint64_t copied = size <= sizeof(key) ? size - copyToUser(to, key, size) : copyStream(key, to, size);
    randomErase(key, sizeof(key));
    return copied != 0 ? (int64_t)copied : -EFAULT;
}

int64_t sysGetrandom(struct InterruptFrame *frame) {
    static constexpr unsigned OPPOSED = GRND_INSECURE | GRND_RANDOM;
    uint64_t to = syscallArgument(frame, 0);
    uint64_t size = syscallArgument(frame, 1);
    unsigned flags = (unsigned)syscallArgument(frame, 2);
    if ((flags & ~(GRND_NONBLOCK | OPPOSED)) != 0 || (flags & OPPOSED) == OPPOSED) {
        return -EINVAL;
    }
    if (size > WRITE_COUNT_MAX) {
        size = WRITE_COUNT_MAX;
    }
    if (!userAccessOk(to, size)) {
        return -EFAULT;
    }
    return size == 0 ? 0 : randomToUser(to, size);
}
