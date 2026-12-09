// mmap(2) and munmap(2) for anonymous memory, as Linux v6.12's ksys_mmap_pgoff, do_mmap, mmap_region and
// do_vmi_munmap (mm/mmap.c, mm/vma.c), with x86-64's address search (arch/x86/kernel/sys_x86_64.c): the checks, the
// flags, where a mapping goes. No pages are mapped here but MAP_POPULATE's; faults map the rest. Pure: no lock taken
// (the caller holds mmapLock, syscall/mmap.c), so the Windows tests run it on fake spaces.
#pragma once

#include "arch/paging.h"
#include "mm/address_space.h"

#include <stdint.h>

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h, linux/mman.h, arch/x86/include/uapi/asm/mman.h).
enum : uint64_t {
    PROT_NONE = 0x0,
    PROT_READ = 0x1,
    PROT_WRITE = 0x2,
    PROT_EXEC = 0x4,
    // For mprotect alone: atomic operations allowed, which x86 always does; the range reaching to the end of a region
    // growing down or up.
    PROT_SEM = 0x8,
    PROT_GROWSDOWN = 0x01000000,
    PROT_GROWSUP = 0x02000000,
};

enum : uint64_t {
    MAP_SHARED = 0x01,
    MAP_PRIVATE = 0x02,
    MAP_SHARED_VALIDATE = 0x03,
    MAP_DROPPABLE = 0x08,
    MAP_TYPE = 0x0f,
    MAP_FIXED = 0x10,
    MAP_ANONYMOUS = 0x20,
    MAP_32BIT = 0x40,
    MAP_ABOVE4G = 0x80,
    MAP_GROWSDOWN = 0x100,
    MAP_LOCKED = 0x2000,
    MAP_NORESERVE = 0x4000,
    MAP_POPULATE = 0x8000,
    MAP_NONBLOCK = 0x10000,
    MAP_HUGETLB = 0x40000,
    MAP_FIXED_NOREPLACE = 0x100000,
};

// MAP_HUGETLB's page size, log2, in bits 26-31; 0 for the default size.
static constexpr unsigned MAP_HUGE_SHIFT = 26;
static constexpr uint64_t MAP_HUGE_MASK = 0x3f;

// Linux's TASK_SIZE on x86-64 with 4-level paging: user space less its last page.
static constexpr uint64_t MMAP_TASK_SIZE = USER_SPACE_END;

// Where MAP_32BIT's bottom-up search looks, [1 GiB, 2 GiB), and how far its start moves with randomization (32 MiB):
// find_start_end.
static constexpr uint64_t MMAP_32BIT_START = 0x40000000;
static constexpr uint64_t MMAP_32BIT_END = 0x80000000;
static constexpr uint64_t MMAP_32BIT_RANGE = 0x02000000;

// mmap's six arguments. A random word is drawn (the space's memory->random) only for a MAP_32BIT search in a space
// with randomize set.
struct MmapRequest {
    uint64_t address;
    uint64_t length;
    uint64_t prot;
    uint64_t flags;
    uint64_t fd;
    uint64_t offset;
};

// Linux's randomize_page: a page between start, rounded up, and start + range, from word.
uint64_t mmapRandomizePage(uint64_t start, uint64_t range, uint64_t word);

// sys_mmap through do_mmap for anonymous memory, mmapLock held for writing: the mapping's address, or a negative
// Linux error code, as Linux checks in this order:
// - -EINVAL for an offset not page-aligned; -EBADF without MAP_ANONYMOUS (no files yet); MAP_HUGETLB's -EINVAL for a
//   size other than the default or 2 MiB, else -ENOMEM (Linux's with its pool empty, as by default);
// - -EINVAL for a length of 0, -ENOMEM for one wrapping when page-aligned, -ENOMEM past max_map_count (Linux's
//   -EOVERFLOW for the offset in pages wrapping cannot happen on 64-bit: it and the length in pages are below 2^52);
// - the address: MAP_FIXED's as given; else the hint if it fits, else the top-down search below mmapBase (from 4 GiB
//   with MAP_ABOVE4G), else bottom-up from mmapLegacyBase; MAP_32BIT bottom-up in [1 GiB, 2 GiB). -ENOMEM for none or
//   one past MMAP_TASK_SIZE; -EINVAL for MAP_FIXED off a page; -EPERM below mmap_min_addr;
// - -EEXIST for MAP_FIXED_NOREPLACE over a region; -EINVAL for a mapping type other than shared, private or
//   droppable, or a shared or droppable one growing down, or droppable and locked;
// - -ENOMEM for a private writable mapping larger than RAM (Linux's OVERCOMMIT_GUESS), unless MAP_NORESERVE;
// - the region added (addressSpaceMapRegion): -ENOMEM, nothing changed, when it cannot be.
// The region takes the space's default flags (mlockall's MCL_FUTURE). *populate is the length to fault in after
// (mmapPopulate): MAP_POPULATE without MAP_NONBLOCK, or a locked region (MAP_LOCKED's or the default's).
// O(log n), n the space's regions.
int64_t mmapMap(struct AddressSpace *space, const struct MmapRequest *request, uint64_t *populate);

// __get_unmapped_area's checks on a chosen address, and security_mmap_addr's: 0; -ENOMEM for a range past
// MMAP_TASK_SIZE, -EINVAL for an address off a page, -EPERM below mmap_min_addr.
int mmapCheckAddress(const struct AddressSpace *space, uint64_t address, uint64_t length);

// Linux's get_unmapped_area: where length bytes, page-aligned, go by mmapMap's rules for flags, then mmapCheckAddress.
// 0 and the address, or -ENOMEM when there is no room.
int mmapPickAddress(const struct AddressSpace *space, uint64_t hint, uint64_t length, uint64_t flags,
                    uint64_t *address);

// Linux's calc_vm_prot_bits: the region flags of PROT_READ, PROT_WRITE and PROT_EXEC, other bits ignored.
enum RegionFlags mmapAccess(uint64_t prot);

// Linux's OVERCOMMIT_GUESS (__vm_enough_memory) with no swap: whether length bytes charged fit in RAM.
bool mmapEnoughMemory(const struct AddressSpace *space, uint64_t length);

// Linux's mm_populate, mmapLock held for reading: each page of [start, start + length) in a region faulted in, written
// in a writable region, read (the zero page) in another; regions locked on fault (REGION_LOCK_ON_FAULT), PROT_NONE
// regions and gaps skipped, and the rest of a region where memory runs out, as Linux ignores populate's errors.
// Returns the page faults that took (addressSpaceFaultIn). O(pages log n).
uint64_t mmapPopulate(struct AddressSpace *space, uint64_t start, uint64_t length);

// The same with the errors told, as __mm_populate without ignore_errors (mlock's): the first refusal ends it, -EFAULT
// for a region without access, -ENOMEM for no memory; else 0. *faults raised by the page faults that took.
int mmapPopulateChecked(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t *faults);

// Where a call's pages are to be faulted in after its write lock is let go: [start, start + length).
struct PopulateRange {
    uint64_t start;
    uint64_t length;
};

// munmap(2), mmapLock held for writing: addressSpaceUnmap of the page-aligned length, whose -EINVAL is Linux's for an
// address off a page, a range past MMAP_TASK_SIZE, and a length of 0 or wrapping when page-aligned.
int mmapUnmap(struct AddressSpace *space, uint64_t address, uint64_t length);
