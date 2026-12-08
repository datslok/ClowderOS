#include "proc/limits.h"

#include "arch/page.h"
#include "arch/syscall.h"
#include "lib/errno.h"
#include "mm/layout.h"

// Linux's INR_OPEN_CUR and INR_OPEN_MAX, and fs.nr_open's default, the most any process may ask for.
static constexpr uint64_t OPEN_FILES_SOFT = 1024;
static constexpr uint64_t OPEN_FILES_HARD = 4096;
static constexpr uint64_t OPEN_FILES_MOST = 1024 * 1024;
// MLOCK_LIMIT and MQ_BYTES_MAX.
static constexpr uint64_t LOCKED_MEMORY = 8 * 1024 * 1024;
static constexpr uint64_t MESSAGE_QUEUE_BYTES = 819'200;
// set_max_threads: threads' stacks may fill an eighth of RAM; MIN_THREADS and MAX_THREADS (FUTEX_TID_MASK).
static constexpr uint64_t STACKS_SHARE = 8;
static constexpr uint64_t THREADS_LEAST = 20;
static constexpr uint64_t THREADS_MOST = 0x3fffffff;

static constexpr struct ResourceLimit UNLIMITED = {.soft = RLIM_INFINITY, .hard = RLIM_INFINITY};

// clang-format off: it would set them in columns.
static struct ResourceLimit defaults[RLIM_NLIMITS] = {
    [RLIMIT_CPU] = UNLIMITED,
    [RLIMIT_FSIZE] = UNLIMITED,
    [RLIMIT_DATA] = UNLIMITED,
    [RLIMIT_STACK] = {.soft = STACK_LIMIT_DEFAULT, .hard = RLIM_INFINITY},
    [RLIMIT_CORE] = {.soft = 0, .hard = RLIM_INFINITY},
    [RLIMIT_RSS] = UNLIMITED,
    [RLIMIT_NOFILE] = {.soft = OPEN_FILES_SOFT, .hard = OPEN_FILES_HARD},
    [RLIMIT_MEMLOCK] = {.soft = LOCKED_MEMORY, .hard = LOCKED_MEMORY},
    [RLIMIT_AS] = UNLIMITED,
    [RLIMIT_LOCKS] = UNLIMITED,
    [RLIMIT_MSGQUEUE] = {.soft = MESSAGE_QUEUE_BYTES, .hard = MESSAGE_QUEUE_BYTES},
    [RLIMIT_RTTIME] = UNLIMITED,
};
// clang-format on

void limitsSetDefaults(uint64_t ramPages) {
    uint64_t threads = ramPages * PAGE_SIZE / (KERNEL_STACK_SIZE * STACKS_SHARE);
    threads = threads < THREADS_LEAST ? THREADS_LEAST : threads > THREADS_MOST ? THREADS_MOST : threads;
    defaults[RLIMIT_NPROC] = (struct ResourceLimit){.soft = threads / 2, .hard = threads / 2};
    defaults[RLIMIT_SIGPENDING] = defaults[RLIMIT_NPROC];
}

struct ResourceLimit limitsDefault(enum LimitedResource resource) {
    return defaults[resource];
}

void limitsStart(struct Limits *limits) {
    *limits = (struct Limits){};
    for (unsigned resource = 0; resource < RLIM_NLIMITS; resource++) {
        limits->values[resource] = defaults[resource];
    }
}

struct ResourceLimit limitsRead(const struct Limits *limits, enum LimitedResource resource) {
    const struct ResourceLimit *limit = &limits->values[resource];
    return (struct ResourceLimit){
        .soft = __atomic_load_n(&limit->soft, __ATOMIC_RELAXED),
        .hard = __atomic_load_n(&limit->hard, __ATOMIC_RELAXED),
    };
}

// Every program is root until credentials exist, so raising a hard limit is allowed (CAP_SYS_RESOURCE).
int limitsChange(struct Limits *limits, unsigned resource, const struct ResourceLimit *new, struct ResourceLimit *old) {
    if (resource >= RLIM_NLIMITS) {
        return -EINVAL;
    }
    resource = (unsigned)indexNospec(resource, RLIM_NLIMITS);
    if (new != nullptr && new->soft > new->hard) {
        return -EINVAL;
    }
    if (new != nullptr && resource == RLIMIT_NOFILE && new->hard > OPEN_FILES_MOST) {
        return -EPERM;
    }
    struct ResourceLimit *limit = &limits->values[resource];
    spinLock(&limits->lock);
    if (old != nullptr) {
        *old = *limit;
    }
    if (new != nullptr) {
        __atomic_store_n(&limit->soft, new->soft, __ATOMIC_RELAXED);
        __atomic_store_n(&limit->hard, new->hard, __ATOMIC_RELAXED);
    }
    spinUnlock(&limits->lock);
    return 0;
}
