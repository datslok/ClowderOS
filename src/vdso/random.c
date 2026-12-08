// The vDSO's getrandom, Linux's lib/vdso/getrandom.c: a ChaCha20 generator in the program's own memory, its key from
// the system call, fetched again when the kernel's generator was reseeded. Fast key erasure as the kernel's
// (lib/random.h): each refill replaces the key, and bytes are zeroed as they are handed out. This file runs in
// programs.
#include "arch/page.h"
#include "lib/errno.h"
#include "mm/mmap.h"
#include "syscall/getrandom.h"
#include "syscall/iovec.h"
#include "vdso/chacha20.h"
#include "vdso/vdso.h"

// What a refill leaves to hand out: its two blocks less the next key.
static constexpr size_t BATCH_SIZE = CHACHA20_PAIR_SIZE - CHACHA20_KEY_SIZE;

// A thread's state, in memory its libc maps as struct RandomStateNeeds says. Droppable, so it may turn to zeros at any
// time, as it does in a fork's child: the generation, never 0 while in use, tells. Volatile, as a signal handler may
// use the same state. 144 bytes, as Linux's.
struct RandomState {
    // Together what a refill writes, so the key is overwritten by the next.
    uint8_t batch[BATCH_SIZE];
    uint8_t key[CHACHA20_KEY_SIZE];
    // The kernel's generation the key is from.
    volatile uint64_t generation;
    // Bytes of the batch handed out.
    volatile uint8_t used;
    volatile bool inUse;
};
static_assert(sizeof(struct RandomState) == 144);
static_assert(offsetof(struct RandomState, key) == BATCH_SIZE);

// Linux's struct vgetrandom_opaque_params.
struct RandomStateNeeds {
    uint32_t stateSize;
    uint32_t mmapProtection;
    uint32_t mmapFlags;
    uint32_t reserved[13];
};

typedef uint64_t UnalignedLong [[gnu::aligned(1), gnu::may_alias]];
typedef uint32_t UnalignedInt [[gnu::aligned(1), gnu::may_alias]];

// Moved, not copied: from is zeroed. Volatile, so the zeros are written and no library function is called for it.
static void moveBytes(uint8_t *to, uint8_t *from, size_t size) {
    for (; size >= sizeof(uint64_t); size -= sizeof(uint64_t)) {
        *(UnalignedLong *)to = *(volatile UnalignedLong *)from;
        *(volatile UnalignedLong *)from = 0;
        to += sizeof(uint64_t);
        from += sizeof(uint64_t);
    }
    // Four bytes are what programs ask for most.
    if (size >= sizeof(uint32_t)) {
        *(UnalignedInt *)to = *(volatile UnalignedInt *)from;
        *(volatile UnalignedInt *)from = 0;
        to += sizeof(uint32_t);
        from += sizeof(uint32_t);
        size -= sizeof(uint32_t);
    }
    for (; size > 0; size--) {
        *to++ = *(volatile uint8_t *)from;
        *(volatile uint8_t *)from++ = 0;
    }
}

static uint64_t kernelGeneration(void) {
    return __atomic_load_n(&vdsoClockPage.randomGeneration, __ATOMIC_ACQUIRE);
}

// What the batch still holds, then whole pairs of blocks straight to the program, then a new batch for the rest.
static void drawFrom(struct RandomState *state, uint8_t *to, size_t size) {
    uint64_t counter = 0;
    for (;;) {
        size_t used = state->used;
        size_t taken = BATCH_SIZE - used < size ? BATCH_SIZE - used : size;
        moveBytes(to, state->batch + used, taken);
        state->used = (uint8_t)(used + taken);
        to += taken;
        size -= taken;
        if (size == 0) {
            return;
        }
        size_t pairs = size / CHACHA20_PAIR_SIZE;
        if (pairs != 0) {
            vdsoChacha20Pairs(to, state->key, &counter, pairs);
            to += pairs * CHACHA20_PAIR_SIZE;
            size -= pairs * CHACHA20_PAIR_SIZE;
        }
        vdsoChacha20Pairs(state->batch, state->key, &counter, 1);
        state->used = 0;
    }
}

// False when the bytes may not be used: no key to be had, or at the end the state is not of the kernel's generation,
// as the kernel reseeded meanwhile, or the state turned to zeros, so others may have the same bytes.
static bool draw(struct RandomState *state, uint8_t *to, size_t size) {
    uint64_t generation = kernelGeneration();
    if (state->generation != generation) {
        // Before the key: after a fork in between, the child's is 0 and it fetches a key of its own.
        state->generation = generation;
        if (systemCall(SYS_getrandom, (uintptr_t)state->key, CHACHA20_KEY_SIZE, 0) != (int64_t)CHACHA20_KEY_SIZE) {
            state->generation = 0;
            return false;
        }
        state->used = BATCH_SIZE;
    }
    drawFrom(state, to, size);
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    return state->generation == kernelGeneration();
}

// The checks and their order are Linux's. With no buffer, size or flags and a stateSize of all ones, it tells what
// state it needs.
int64_t __vdso_getrandom(void *buffer, size_t size, unsigned flags, void *memory, size_t stateSize) {
    if (stateSize == SIZE_MAX && buffer == nullptr && size == 0 && flags == 0) {
        *(struct RandomStateNeeds *)memory = (struct RandomStateNeeds){
            .stateSize = sizeof(struct RandomState),
            .mmapProtection = PROT_READ | PROT_WRITE,
            .mmapFlags = MAP_DROPPABLE | MAP_ANONYMOUS,
        };
        return 0;
    }
    struct RandomState *state = memory;
    // Pages are dropped one by one, so a state on two could lose half.
    if ((uintptr_t)state % PAGE_SIZE + sizeof(*state) > PAGE_SIZE) {
        return -EFAULT;
    }
    if ((flags & ~(GRND_NONBLOCK | GRND_RANDOM | GRND_INSECURE)) != 0 || stateSize != sizeof(*state)) {
        return systemCall(SYS_getrandom, (uintptr_t)buffer, size, flags);
    }
    if (size == 0) {
        return 0;
    }
    // In a signal handler that interrupted a draw from this state.
    if (state->inUse) {
        return systemCall(SYS_getrandom, (uintptr_t)buffer, size, flags);
    }
    state->inUse = true;
    size_t given = size < WRITE_COUNT_MAX ? size : WRITE_COUNT_MAX;
    // Twice, then the system call: a state dropped over and over must not keep the program here.
    bool drawn = draw(state, buffer, given) || draw(state, buffer, given);
    state->inUse = false;
    return drawn ? (int64_t)given : systemCall(SYS_getrandom, (uintptr_t)buffer, size, flags);
}

[[gnu::weak, gnu::alias("__vdso_getrandom")]] int64_t getrandom(void *buffer, size_t size, unsigned flags, void *memory,
                                                                size_t stateSize);
