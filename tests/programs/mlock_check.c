// A static Linux program locking its memory by mlock(2), mlock2(2), munlock(2), mmap's MAP_LOCKED, mlockall(2) and
// munlockall(2), built by Clang without a libc (the Makefile's programs; tests/programs/start.S). Each answer is
// checked against Linux's: the refusals, pages faulted in at once (getrusage's minor faults count them, as Linux's),
// locked pages kept from MADV_DONTNEED, a locked block faulted in as mprotect makes it writable and mremap grows it,
// and mlockall's MCL_FUTURE locking new blocks and the heap's growth. A failed check ends
// it by exit_group with the check's number; once all passed it says so and ends with 0.
#include "syscalls.h"

#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t PAGES = 4;

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h, linux/mman.h).
static constexpr uint64_t PROT_NONE = 0x0;
static constexpr uint64_t PROT_READ = 0x1;
static constexpr uint64_t PROT_WRITE = 0x2;
static constexpr uint64_t MAP_PRIVATE = 0x02;
static constexpr uint64_t MAP_ANONYMOUS = 0x20;
static constexpr uint64_t MAP_LOCKED = 0x2000;
static constexpr uint64_t MREMAP_MAYMOVE = 1;
static constexpr uint64_t MADV_DONTNEED = 4;
static constexpr uint64_t MADV_DONTNEED_LOCKED = 24;
static constexpr uint64_t MLOCK_ONFAULT = 1;
static constexpr uint64_t MCL_CURRENT = 1;
static constexpr uint64_t MCL_FUTURE = 2;
static constexpr uint64_t MCL_ONFAULT = 4;
static constexpr long ENOMEM = 12;
static constexpr long EINVAL = 22;

static const char PASSED[] = "mlock_check: memory locked, faulted in and kept as Linux's\n";

static long map(uint64_t length, uint64_t prot, uint64_t flags) {
    return linuxCall6(SYS_mmap, 0, length, prot, MAP_PRIVATE | MAP_ANONYMOUS | flags, UINT64_MAX, 0);
}

static volatile unsigned char *bytesAt(uint64_t address) {
    return (volatile unsigned char *)(uintptr_t)address;
}

static int64_t minorFaults(void) {
    struct Rusage usage = {};
    return linuxCall3(SYS_getrusage, 0, (uint64_t)(uintptr_t)&usage, 0) == 0 ? usage.minorFaults : -1;
}

// mlock2's flags are an int: the register's upper half is ignored; anything but MLOCK_ONFAULT is refused.
static int checkRefused(uint64_t start) {
    if (linuxCall3(SYS_mlock2, start, PAGE, 2) != -EINVAL || linuxCall3(SYS_mlock2, start, PAGE, 1ull << 32) != 0) {
        return 1;
    }
    if (linuxCall3(SYS_munlock, start, PAGE, 0) != 0 || linuxCall3(SYS_mlock, PAGE, PAGE, 0) != -ENOMEM) {
        return 2;
    }
    long none = map(PAGE, PROT_NONE, 0);
    // A region without access is locked, but its populate fails: -ENOMEM, as Linux.
    return none <= 0 || linuxCall3(SYS_mlock, (uint64_t)none, PAGE, 0) != -ENOMEM ? 3 : 0;
}

// Every page of a new block written at once, one fault each, so the program's own writes take none; MADV_DONTNEED
// refused until munlock, MADV_DONTNEED_LOCKED dropping them anyway.
static int checkLocked(void) {
    long block = map(PAGES * PAGE, PROT_READ | PROT_WRITE, 0);
    uint64_t start = (uint64_t)block;
    int64_t before = minorFaults();
    if (block <= 0 || linuxCall3(SYS_mlock, start + 1, PAGES * PAGE - 1, 0) != 0 ||
        minorFaults() != before + (int64_t)PAGES) {
        return 4;
    }
    for (uint64_t page = 0; page < PAGES; page++) {
        bytesAt(start + page * PAGE)[0] = 5;
    }
    if (minorFaults() != before + (int64_t)PAGES) {
        return 5;
    }
    if (linuxCall3(SYS_madvise, start, PAGE, MADV_DONTNEED) != -EINVAL || bytesAt(start)[0] != 5) {
        return 6;
    }
    if (linuxCall3(SYS_madvise, start, PAGE, MADV_DONTNEED_LOCKED) != 0 || bytesAt(start)[0] != 0) {
        return 7;
    }
    if (linuxCall3(SYS_munlock, start + PAGE, PAGE, 0) != 0 ||
        linuxCall3(SYS_madvise, start + PAGE, PAGE, MADV_DONTNEED) != 0 || bytesAt(start + PAGE)[0] != 0) {
        return 8;
    }
    return 0;
}

// MLOCK_ONFAULT locks without a fault; MAP_LOCKED faults in at once.
static int checkOnFaultAndMapLocked(void) {
    long block = map(PAGES * PAGE, PROT_READ | PROT_WRITE, 0);
    int64_t before = minorFaults();
    if (block <= 0 || linuxCall3(SYS_mlock2, (uint64_t)block, PAGES * PAGE, MLOCK_ONFAULT) != 0 ||
        minorFaults() != before) {
        return 9;
    }
    long locked = map(PAGES * PAGE, PROT_READ | PROT_WRITE, MAP_LOCKED);
    return locked <= 0 || minorFaults() != before + (int64_t)PAGES ? 10 : 0;
}

// A locked read-only block holds the zero page; made writable, each page is written at once; grown, the new pages too.
static int checkProtectAndRemap(void) {
    int64_t before = minorFaults();
    long block = map(2 * PAGE, PROT_READ, MAP_LOCKED);
    if (block <= 0 || minorFaults() != before + 2) {
        return 11;
    }
    uint64_t start = (uint64_t)block;
    if (linuxCall3(SYS_mprotect, start, 2 * PAGE, PROT_READ | PROT_WRITE) != 0 || minorFaults() != before + 4) {
        return 12;
    }
    long grown = linuxCall6(SYS_mremap, start, 2 * PAGE, 5 * PAGE, MREMAP_MAYMOVE, 0, 0);
    return grown <= 0 || minorFaults() != before + 7 ? 13 : 0;
}

// mlockall's flags are an int, refused as Linux's; MCL_FUTURE faults new blocks and the heap's growth in at once, not
// with MCL_ONFAULT; munlockall lets MADV_DONTNEED drop them.
static int checkLockAllFuture(void) {
    if (linuxCall3(SYS_mlockall, 0, 0, 0) != -EINVAL || linuxCall3(SYS_mlockall, MCL_ONFAULT, 0, 0) != -EINVAL ||
        linuxCall3(SYS_mlockall, MCL_FUTURE | 1ull << 32, 0, 0) != 0) {
        return 15;
    }
    int64_t before = minorFaults();
    long block = map(PAGES * PAGE, PROT_READ | PROT_WRITE, 0);
    uint64_t heap = (uint64_t)linuxCall3(SYS_brk, 0, 0, 0);
    uint64_t heapEnd = (heap + PAGE - 1) / PAGE * PAGE + 2 * PAGE;
    if (block <= 0 || (uint64_t)linuxCall3(SYS_brk, heapEnd, 0, 0) != heapEnd ||
        minorFaults() != before + (int64_t)PAGES + 2) {
        return 16;
    }
    before = minorFaults();
    if (linuxCall3(SYS_mlockall, MCL_FUTURE | MCL_ONFAULT, 0, 0) != 0 || map(PAGES * PAGE, PROT_READ, 0) <= 0 ||
        minorFaults() != before) {
        return 17;
    }
    if (linuxCall3(SYS_madvise, (uint64_t)block, PAGE, MADV_DONTNEED) != -EINVAL ||
        linuxCall3(SYS_munlockall, 0, 0, 0) != 0 ||
        linuxCall3(SYS_madvise, (uint64_t)block, PAGE, MADV_DONTNEED) != 0) {
        return 18;
    }
    return map(PAGES * PAGE, PROT_READ | PROT_WRITE, 0) <= 0 || minorFaults() != before ? 19 : 0;
}

// MCL_CURRENT faults every page in at once, a writable block's written: the program's writes then take none.
static int checkLockAllCurrent(void) {
    long block = map(PAGES * PAGE, PROT_READ | PROT_WRITE, 0);
    int64_t before = minorFaults();
    if (block <= 0 || linuxCall3(SYS_mlockall, MCL_CURRENT, 0, 0) != 0 || minorFaults() < before + (int64_t)PAGES) {
        return 20;
    }
    before = minorFaults();
    for (uint64_t page = 0; page < PAGES; page++) {
        bytesAt((uint64_t)block + page * PAGE)[0] = 7;
    }
    if (minorFaults() != before || linuxCall3(SYS_madvise, (uint64_t)block, PAGE, MADV_DONTNEED) != -EINVAL) {
        return 21;
    }
    return linuxCall3(SYS_munlockall, 0, 0, 0) != 0 ? 22 : 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    long mapped = map(PAGES * PAGE, PROT_READ | PROT_WRITE, 0);
    if (mapped <= 0) {
        return 14;
    }
    int failed = checkRefused((uint64_t)mapped);
    if (failed == 0) {
        failed = checkLocked();
    }
    if (failed == 0) {
        failed = checkOnFaultAndMapLocked();
    }
    if (failed == 0) {
        failed = checkProtectAndRemap();
    }
    if (failed == 0) {
        failed = checkLockAllFuture();
    }
    if (failed == 0) {
        failed = checkLockAllCurrent();
    }
    if (failed == 0) {
        linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    }
    return failed;
}
