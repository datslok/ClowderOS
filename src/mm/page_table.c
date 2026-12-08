#include "mm/page_table.h"

#include "arch/paging.h"
#include "lib/errno.h"

#include <stddef.h>

// Levels counted from the top: 0 the top table, 1 the 1 GiB entries, 2 the 2 MiB entries, 3 the 4 KiB ones.
static constexpr unsigned LEVEL_1G = 1;
static constexpr unsigned LEVEL_2M = 2;
static constexpr unsigned LEVEL_4K = 3;

// The most physical address an entry holds: 52 bits.
static constexpr uint64_t PHYSICAL_LIMIT = 1ull << 52;

static uint64_t *tableAt(const struct PageTableMemory *memory, uint64_t physical) {
    return memory->reach(memory->context, physical);
}

static size_t indexAt(uint64_t virtual, unsigned level) {
    return (virtual >> PAGE_LEVEL_SHIFTS[level]) & (PAGE_TABLE_ENTRIES - 1);
}

static uint64_t pageSizeAt(unsigned level) {
    return 1ull << PAGE_LEVEL_SHIFTS[level];
}

// A leaf holding a page: present, or kept by PAGE_NONE. Nothing else is ever left in an entry not present.
static bool leafIsUsed(uint64_t entry) {
    return (entry & (PAGE_PRESENT | PAGE_NONE)) != 0;
}

// The physical page of a used 4 KiB leaf.
static uint64_t leafPage(uint64_t entry) {
    return ((entry & PAGE_PRESENT) != 0 ? entry : ~entry) & PAGE_ADDRESS_MASK;
}

int pageTableCreate(const struct PageTableMemory *memory, uint64_t *root) {
    return memory->allocatePair != nullptr ? memory->allocatePair(memory->context, root)
                                           : memory->allocate(memory->context, root);
}

void pageTableDestroy(const struct PageTableMemory *memory, uint64_t root) {
    if (memory->freePair != nullptr) {
        memory->freePair(memory->context, root);
    } else {
        memory->free(memory->context, root);
    }
}

// The same entry in the pair's second page, the user's: Linux's kernel_to_user_pgdp.
static uint64_t *userTwin(uint64_t *topSlot) {
    return topSlot + PAGE_TABLE_ENTRIES;
}

// A table entry's bits for virtual: present and writable, so the leaf alone decides; in the user half also the user
// bit, which the CPU wants at every level before user code passes (Linux's _PAGE_TABLE and _KERNPG_TABLE).
static uint64_t tableBitsFor(uint64_t virtual) {
    return PAGE_PRESENT | PAGE_WRITE | (pageIsUserHalf(virtual) ? PAGE_USER : 0);
}

// A top-level entry of a pair's user half, which the kernel's table never runs code through.
static bool isPairedTop(const struct PageTableMemory *memory, uint64_t virtual, unsigned level) {
    return level == 0 && memory->allocatePair != nullptr && pageIsUserHalf(virtual);
}

// A new table hooked into the empty entry at slot, unless another core hooked one first: then ours goes back and
// theirs is used, as Linux's __pte_alloc_kernel re-checks under its lock; a compare-exchange makes it with no lock.
// Released, so a core that reads the entry sees the new table zeroed. Returns the entry as it now stands.
static int hookTable(const struct PageTableMemory *memory, uint64_t *slot, uint64_t seen, uint64_t virtual,
                     unsigned level, uint64_t *now) {
    uint64_t physical = 0;
    int error = memory->allocate(memory->context, &physical);
    if (error != 0) {
        return error;
    }
    uint64_t made = physical | tableBitsFor(virtual) | (isPairedTop(memory, virtual, level) ? PAGE_NO_EXECUTE : 0);
    if (__atomic_compare_exchange_n(slot, &seen, made, false, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
        *now = made;
        return 0;
    }
    // Early tables never go back (no free): only one core runs then, so no race can reach here.
    if (memory->free != nullptr) {
        memory->free(memory->context, physical);
    }
    *now = seen;
    return 0;
}

// A pair's top-level entry, as read, put in the user's table too, there for running code. By every walk that finds it
// missing there, not only the one that hooked the table: that core may be slow to come here, and a program on this one
// would fault until it did. They all store the same table; an accessed bit lost is only set again.
static void mirrorTop(uint64_t *slot, uint64_t value) {
    if ((__atomic_load_n(userTwin(slot), __ATOMIC_RELAXED) & PAGE_PRESENT) == 0) {
        __atomic_store_n(userTwin(slot), value & ~PAGE_NO_EXECUTE, __ATOMIC_RELEASE);
    }
}

// The entry at level leafLevel for virtual, making the tables above it as needed; -EEXIST when a huge page already
// covers it. Cores may map at once: their ranges differ, but the tables above them may be shared (hookTable).
static int entryFor(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, unsigned leafLevel,
                    uint64_t **entry) {
    uint64_t table = root;
    for (unsigned level = 0; level < leafLevel; level++) {
        uint64_t *slot = &tableAt(memory, table)[indexAt(virtual, level)];
        uint64_t value = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
        if ((value & PAGE_PRESENT) == 0) {
            int error = hookTable(memory, slot, value, virtual, level, &value);
            if (error != 0) {
                return error;
            }
        }
        if ((value & PAGE_HUGE) != 0) {
            return -EEXIST;
        }
        if (isPairedTop(memory, virtual, level)) {
            mirrorTop(slot, value);
        }
        table = value & PAGE_ADDRESS_MASK;
    }
    *entry = &tableAt(memory, table)[indexAt(virtual, leafLevel)];
    return 0;
}

// The level of the largest page that fits at these addresses with size bytes left.
static unsigned leafLevelFor(uint64_t virtual, uint64_t physical, uint64_t size, uint64_t largestPage) {
    for (unsigned level = LEVEL_1G; level < LEVEL_4K; level++) {
        uint64_t pageSize = pageSizeAt(level);
        if (pageSize <= largestPage && (virtual | physical) % pageSize == 0 && size >= pageSize) {
            return level;
        }
    }
    return LEVEL_4K;
}

static bool rangeIsValid(uint64_t virtual, uint64_t physical, uint64_t size, uint64_t flags, uint64_t largestPage) {
    if ((virtual | physical | size) % PAGE_SIZE != 0 || size == 0 || (flags & (PAGE_ADDRESS_MASK | PAGE_HUGE)) != 0) {
        return false;
    }
    if (largestPage != PAGE_SIZE && largestPage != PAGE_SIZE_2M && largestPage != PAGE_SIZE_1G) {
        return false;
    }
    if (physical >= PHYSICAL_LIMIT || size > PHYSICAL_LIMIT - physical) {
        return false;
    }
    // No wrap past the top, both ends canonical. A range from one half to the other would span the hole between them,
    // longer than the physical limit above allows, so both ends canonical means one half.
    uint64_t last = virtual + (size - 1);
    return last >= virtual && pageIsCanonical(virtual) && pageIsCanonical(last);
}

int pageTableMap(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t physical,
                 uint64_t size, uint64_t flags, uint64_t largestPage) {
    if (!rangeIsValid(virtual, physical, size, flags, largestPage)) {
        return -EINVAL;
    }
    while (size > 0) {
        unsigned level = leafLevelFor(virtual, physical, size, largestPage);
        uint64_t *entry = nullptr;
        int error = entryFor(memory, root, virtual, level, &entry);
        if (error != 0) {
            return error;
        }
        if (leafIsUsed(*entry)) {
            return -EEXIST;
        }
        uint64_t huge = level == LEVEL_4K ? 0 : PAGE_HUGE;
        *entry = physical | (flags & ~memory->dropped) | huge | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY;
        uint64_t pageSize = pageSizeAt(level);
        virtual += pageSize;
        physical += pageSize;
        size -= pageSize;
    }
    return 0;
}

static bool tableIsEmpty(const struct PageTableMemory *memory, uint64_t table) {
    const uint64_t *entries = tableAt(memory, table);
    for (size_t index = 0; index < PAGE_TABLE_ENTRIES; index++) {
        if (leafIsUsed(entries[index])) {
            return false;
        }
    }
    return true;
}

int pageTableUnhookEmptyTable(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t *table) {
    *table = 0;
    if (virtual % PAGE_SIZE_2M != 0 || !pageIsCanonical(virtual)) {
        return -EINVAL;
    }
    uint64_t current = root;
    for (unsigned level = 0;; level++) {
        uint64_t *slot = &tableAt(memory, current)[indexAt(virtual, level)];
        if ((*slot & PAGE_PRESENT) == 0) {
            return 0;
        }
        if ((*slot & (PAGE_HUGE | PAGE_SHARED_TABLE)) != 0) {
            return -EEXIST;
        }
        current = *slot & PAGE_ADDRESS_MASK;
        if (level == LEVEL_2M) {
            if (!tableIsEmpty(memory, current)) {
                return -EEXIST;
            }
            *slot = 0;
            *table = current;
            return 0;
        }
    }
}

// The shared table whose entries are level's (LEVEL_4K: each the leaf; above it: each the shared table below), made
// on first use and kept in shared.
static int sharedTable(const struct PageTableMemory *memory, uint64_t shared[PAGE_LEVELS], unsigned level,
                       uint64_t leaf, uint64_t *table) {
    if (shared[level] != 0) {
        *table = shared[level];
        return 0;
    }
    uint64_t entry = leaf;
    if (level < LEVEL_4K) {
        uint64_t below = 0;
        int error = sharedTable(memory, shared, level + 1, leaf, &below);
        if (error != 0) {
            return error;
        }
        entry = below | PAGE_PRESENT | PAGE_SHARED_TABLE;
    }
    int error = memory->allocate(memory->context, &shared[level]);
    if (error != 0) {
        return error;
    }
    uint64_t *entries = tableAt(memory, shared[level]);
    for (size_t index = 0; index < PAGE_TABLE_ENTRIES; index++) {
        entries[index] = entry;
    }
    *table = shared[level];
    return 0;
}

int pageTableMapRepeated(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size,
                         uint64_t physical, uint64_t flags) {
    bool pageIsValid = physical % PAGE_SIZE == 0 && physical < PHYSICAL_LIMIT;
    if (!rangeIsValid(virtual, 0, size, flags, PAGE_SIZE) || !pageIsValid || (flags & PAGE_WRITE) != 0) {
        return -EINVAL;
    }
    // shared[level]: the shared table at that level, 0 until made. Entries pointing to them are present only, not
    // writable, so no level allows a write.
    uint64_t shared[PAGE_LEVELS] = {};
    uint64_t leaf = physical | (flags & ~memory->dropped) | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY;
    while (size > 0) {
        unsigned level = leafLevelFor(virtual, 0, size, PAGE_SIZE_1G);
        uint64_t *entry = nullptr;
        int error = entryFor(memory, root, virtual, level, &entry);
        if (error != 0) {
            return error;
        }
        if ((*entry & PAGE_PRESENT) != 0) {
            return -EEXIST;
        }
        if (level == LEVEL_4K) {
            *entry = leaf;
        } else {
            uint64_t table = 0;
            error = sharedTable(memory, shared, level + 1, leaf, &table);
            if (error != 0) {
                return error;
            }
            *entry = table | PAGE_PRESENT | PAGE_SHARED_TABLE;
        }
        uint64_t pageSize = pageSizeAt(level);
        virtual += pageSize;
        size -= pageSize;
    }
    return 0;
}

// The present leaf covering virtual and its level; nullptr and the level of the missing entry when nothing maps it.
// -EINVAL below a shared table.
static int leafAt(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t **leaf,
                  unsigned *level) {
    uint64_t table = root;
    for (*level = 0; *level < PAGE_LEVELS; (*level)++) {
        uint64_t *entry = &tableAt(memory, table)[indexAt(virtual, *level)];
        if ((*entry & PAGE_PRESENT) == 0) {
            *leaf = nullptr;
            return 0;
        }
        if ((*entry & PAGE_SHARED_TABLE) != 0) {
            return -EINVAL;
        }
        if (*level == LEVEL_4K || (*level != 0 && (*entry & PAGE_HUGE) != 0)) {
            *leaf = entry;
            return 0;
        }
        table = *entry & PAGE_ADDRESS_MASK;
    }
    return -EINVAL;
}

// What a walk does to each leaf: keeps the bits in keep, adds those in set; holes skipped or refused.
struct LeafChange {
    uint64_t keep;
    uint64_t set;
    bool holesRefused;
};

// Walks [virtual, virtual + size) a page or a hole at a time: -EINVAL for a page the range cuts or a shared table,
// -EFAULT for a hole when the change refuses them, otherwise each leaf changed when apply says so.
static int walkLeaves(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size,
                      const struct LeafChange *change, bool apply) {
    while (size > 0) {
        uint64_t *leaf = nullptr;
        unsigned level = 0;
        int error = leafAt(memory, root, virtual, &leaf, &level);
        if (error != 0) {
            return error;
        }
        uint64_t pageSize = pageSizeAt(level);
        uint64_t step = pageSize - (virtual & (pageSize - 1));
        if (leaf == nullptr && change->holesRefused) {
            return -EFAULT;
        }
        if (leaf != nullptr) {
            if (step != pageSize || step > size) {
                return -EINVAL;
            }
            if (apply) {
                *leaf = (*leaf & change->keep) | change->set;
            }
        }
        if (step >= size) {
            return 0;
        }
        virtual += step;
        size -= step;
    }
    return 0;
}

// Checked whole first, so a refused range changes nothing.
static int changeLeaves(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size,
                        const struct LeafChange *change) {
    if (!rangeIsValid(virtual, 0, size, 0, PAGE_SIZE)) {
        return -EINVAL;
    }
    int error = walkLeaves(memory, root, virtual, size, change, false);
    if (error != 0) {
        return error;
    }
    return walkLeaves(memory, root, virtual, size, change, true);
}

int pageTableUnmap(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size) {
    const struct LeafChange cleared = {.keep = 0, .set = 0, .holesRefused = false};
    return changeLeaves(memory, root, virtual, size, &cleared);
}

// The bits pageTableChange may touch: the rights, nothing that says where or how the page is mapped.
static constexpr uint64_t RIGHTS = PAGE_WRITE | PAGE_NO_EXECUTE;

int pageTableChange(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size, uint64_t set,
                    uint64_t clear) {
    if (((set | clear) & ~RIGHTS) != 0) {
        return -EINVAL;
    }
    const struct LeafChange rights = {.keep = ~clear, .set = set & ~clear, .holesRefused = true};
    return changeLeaves(memory, root, virtual, size, &rights);
}

int pageTablePrepareTop(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size) {
    if (!rangeIsValid(virtual, 0, size, 0, PAGE_SIZE)) {
        return -EINVAL;
    }
    size_t last = indexAt(virtual + (size - 1), 0);
    for (size_t index = indexAt(virtual, 0); index <= last; index++) {
        uint64_t *slot = &tableAt(memory, root)[index];
        uint64_t value = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
        if ((value & PAGE_PRESENT) != 0) {
            continue;
        }
        int error = hookTable(memory, slot, value, virtual, 0, &value);
        if (error != 0) {
            return error;
        }
    }
    return 0;
}

void pageTableCopyKernelHalf(const struct PageTableMemory *memory, uint64_t from, uint64_t to) {
    const uint64_t *source = tableAt(memory, from);
    uint64_t *target = tableAt(memory, to);
    for (size_t index = PAGE_TABLE_ENTRIES / 2; index < PAGE_TABLE_ENTRIES; index++) {
        target[index] = source[index];
    }
}

void pageTableShareTop(const struct PageTableMemory *memory, uint64_t from, uint64_t to, uint64_t virtual) {
    tableAt(memory, to)[indexAt(virtual, 0)] = tableAt(memory, from)[indexAt(virtual, 0)];
}

uint64_t pageTableMapped(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size) {
    if (!rangeIsValid(virtual, 0, size, 0, PAGE_SIZE)) {
        return UINT64_MAX;
    }
    uint64_t mapped = 0;
    while (true) {
        uint64_t *leaf = nullptr;
        unsigned level = 0;
        if (leafAt(memory, root, virtual, &leaf, &level) != 0) {
            return UINT64_MAX;
        }
        uint64_t step = pageSizeAt(level) - (virtual & (pageSizeAt(level) - 1));
        step = step < size ? step : size;
        mapped += leaf != nullptr ? step : 0;
        if (step == size) {
            return mapped;
        }
        virtual += step;
        size -= step;
    }
}

// Where a release walks and where its tables may go: pageTableRelease's arguments.
struct ReleaseBounds {
    uint64_t floor;
    uint64_t ceiling;
    const struct PageRelease *release;
};

// The entries of table, at level and reaching from base, that [start, end) overlaps: each leaf it covers handed over;
// each table below walked, and when its whole reach lies within the floor and ceiling, walked whole, cleared and
// handed over after its entries. User tables never hold shared tables (pageTableMapRepeated is the kernel's).
static void releaseEntries(const struct PageTableMemory *memory, uint64_t table, unsigned level, uint64_t base,
                           uint64_t start, uint64_t end, const struct ReleaseBounds *bounds) {
    const struct PageRelease *release = bounds->release;
    uint64_t pageSize = pageSizeAt(level);
    uint64_t *entries = tableAt(memory, table);
    size_t last = (end - 1 - base) / pageSize;
    for (size_t index = (start - base) / pageSize; index <= last; index++) {
        uint64_t entry = entries[index];
        if (!leafIsUsed(entry) || (entry & PAGE_SHARED_TABLE) != 0) {
            continue;
        }
        uint64_t reachStart = base + index * pageSize;
        uint64_t reachEnd = reachStart + pageSize;
        if (level == LEVEL_4K || (entry & PAGE_HUGE) != 0) {
            if (reachStart >= start && reachEnd <= end) {
                entries[index] = 0;
                release->page(release->context, reachStart, leafPage(entry) & ~(pageSize - 1), pageSize);
            }
            continue;
        }
        uint64_t below = entry & PAGE_ADDRESS_MASK;
        uint64_t from = reachStart > start ? reachStart : start;
        if (release->table == nullptr || reachStart < bounds->floor || reachEnd > bounds->ceiling) {
            releaseEntries(memory, below, level + 1, reachStart, from, reachEnd < end ? reachEnd : end, bounds);
            continue;
        }
        releaseEntries(memory, below, level + 1, reachStart, reachStart, reachEnd, bounds);
        entries[index] = 0;
        if (level == 0 && memory->allocatePair != nullptr) {
            *userTwin(&entries[index]) = 0;
        }
        release->table(release->context, from, below);
    }
}

int pageTableRelease(const struct PageTableMemory *memory, uint64_t root, uint64_t start, uint64_t end, uint64_t floor,
                     uint64_t ceiling, const struct PageRelease *release) {
    bool ordered = floor <= start && start < end && end <= ceiling && ceiling <= USER_HALF_END;
    if ((start | end | floor | ceiling) % PAGE_SIZE != 0 || !ordered) {
        return -EINVAL;
    }
    const struct ReleaseBounds bounds = {.floor = floor, .ceiling = ceiling, .release = release};
    releaseEntries(memory, root, 0, 0, start, end, &bounds);
    return 0;
}

// The leaf with protection's rights, its memory type, accessed and dirty bits kept.
static uint64_t protectLeaf(uint64_t entry, const struct PageProtection *protection) {
    uint64_t page = leafPage(entry);
    uint64_t kept = entry & ~(PAGE_ADDRESS_MASK | PAGE_PRESENT | PAGE_NONE | PAGE_USER | RIGHTS);
    if (protection->rights == PAGE_NONE) {
        return (~page & PAGE_ADDRESS_MASK) | kept | PAGE_NONE;
    }
    bool readOnly = page == protection->readOnlyPage || physicalRangeHolds(&protection->readOnlyRange, page);
    uint64_t rights = readOnly ? protection->rights & ~PAGE_WRITE : protection->rights;
    return page | kept | rights | PAGE_USER | PAGE_PRESENT;
}

// The entries of table, at level and reaching from base, that [start, end) overlaps. User code has no huge pages yet,
// nor shared tables: both are left alone.
static void protectEntries(const struct PageTableMemory *memory, uint64_t table, unsigned level, uint64_t base,
                           uint64_t start, uint64_t end, const struct PageProtection *protection) {
    uint64_t pageSize = pageSizeAt(level);
    uint64_t *entries = tableAt(memory, table);
    size_t last = (end - 1 - base) / pageSize;
    for (size_t index = (start - base) / pageSize; index <= last; index++) {
        uint64_t entry = entries[index];
        uint64_t reachStart = base + index * pageSize;
        if (!leafIsUsed(entry)) {
            continue;
        }
        if (level == LEVEL_4K) {
            entries[index] = protectLeaf(entry, protection);
            if ((entry & PAGE_PRESENT) != 0 && entries[index] != entry) {
                protection->changed(protection->context, reachStart);
            }
        } else if ((entry & (PAGE_HUGE | PAGE_SHARED_TABLE)) == 0) {
            uint64_t reachEnd = reachStart + pageSize;
            protectEntries(memory, entry & PAGE_ADDRESS_MASK, level + 1, reachStart,
                           reachStart > start ? reachStart : start, reachEnd < end ? reachEnd : end, protection);
        }
    }
}

int pageTableProtect(const struct PageTableMemory *memory, uint64_t root, uint64_t start, uint64_t end,
                     const struct PageProtection *protection) {
    bool rightsAreValid = protection->rights == PAGE_NONE || (protection->rights & ~RIGHTS) == 0;
    if ((start | end) % PAGE_SIZE != 0 || start >= end || end > USER_HALF_END || !rightsAreValid) {
        return -EINVAL;
    }
    protectEntries(memory, root, 0, 0, start, end, protection);
    return 0;
}

// The entry for virtual at level; nullptr when there is nothing below it or a missing table above it, *reach then the
// bytes from virtual to the end of what is missing. A 4 KiB entry is returned used or not.
static uint64_t *findEntry(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, unsigned level,
                           uint64_t *reach) {
    uint64_t table = root;
    for (unsigned above = 0;; above++) {
        uint64_t *slot = &tableAt(memory, table)[indexAt(virtual, above)];
        if (above == LEVEL_4K) {
            return slot;
        }
        if (!leafIsUsed(*slot)) {
            *reach = pageSizeAt(above) - virtual % pageSizeAt(above);
            return nullptr;
        }
        if (above == level) {
            return slot;
        }
        table = *slot & PAGE_ADDRESS_MASK;
    }
}

// The bytes from both addresses that stay within one table of 4 KiB entries each, at most left (Linux's get_extent).
static uint64_t runWithinTables(uint64_t from, uint64_t to, uint64_t left) {
    uint64_t offset = from % PAGE_SIZE_2M > to % PAGE_SIZE_2M ? from % PAGE_SIZE_2M : to % PAGE_SIZE_2M;
    return PAGE_SIZE_2M - offset < left ? PAGE_SIZE_2M - offset : left;
}

struct PageMove {
    uint64_t from;
    uint64_t to;
    uint64_t size;
    // nullptr to make the tables only.
    void (*moved)(void *context, uint64_t first, uint64_t last);
    void *context;
};

static void moveLeaves(const struct PageMove *move, uint64_t *source, uint64_t *target, uint64_t from, uint64_t size) {
    for (size_t index = 0; index < size / PAGE_SIZE; index++) {
        uint64_t entry = source[index];
        if (!leafIsUsed(entry)) {
            continue;
        }
        source[index] = 0;
        target[index] = entry;
        if ((entry & PAGE_PRESENT) != 0) {
            move->moved(move->context, from + index * PAGE_SIZE, from + index * PAGE_SIZE);
        }
    }
}

// Piece by piece, each the largest both alignments and the size left allow. User code has no huge pages yet.
static int walkMove(const struct PageTableMemory *memory, uint64_t root, const struct PageMove *move) {
    uint64_t step = 0;
    for (uint64_t done = 0; done < move->size; done += step) {
        uint64_t from = move->from + done;
        uint64_t to = move->to + done;
        unsigned level = leafLevelFor(from, to, move->size - done, PAGE_SIZE_1G);
        uint64_t *source = findEntry(memory, root, from, level, &step);
        if (source == nullptr) {
            continue;
        }
        step = level == LEVEL_4K ? runWithinTables(from, to, move->size - done) : pageSizeAt(level);
        uint64_t *target = nullptr;
        int error = entryFor(memory, root, to, level, &target);
        if (error != 0) {
            return error;
        }
        if (move->moved == nullptr) {
            continue;
        }
        if (level == LEVEL_4K) {
            moveLeaves(move, source, target, from, step);
            continue;
        }
        uint64_t left = *target;
        *target = *source;
        *source = left;
        move->moved(move->context, from, from + step - PAGE_SIZE);
    }
    return 0;
}

static bool isUserRange(uint64_t start, uint64_t size) {
    return (start | size) % PAGE_SIZE == 0 && size != 0 && size <= USER_HALF_END && start <= USER_HALF_END - size;
}

int pageTablePrepareMove(const struct PageTableMemory *memory, uint64_t root, uint64_t from, uint64_t to,
                         uint64_t size) {
    if (!isUserRange(from, size) || !isUserRange(to, size) || (from < to + size && to < from + size)) {
        return -EINVAL;
    }
    const struct PageMove move = {.from = from, .to = to, .size = size};
    return walkMove(memory, root, &move);
}

void pageTableMove(const struct PageTableMemory *memory, uint64_t root, uint64_t from, uint64_t to, uint64_t size,
                   void (*moved)(void *context, uint64_t first, uint64_t last), void *context) {
    const struct PageMove move = {.from = from, .to = to, .size = size, .moved = moved, .context = context};
    walkMove(memory, root, &move);
}

// pageTableFreeUserHalf's caller and the tables' memory, for its release.
struct HalfFree {
    const struct PageTableMemory *memory;
    PageLeafFree *freeLeaf;
    void *context;
};

static void freeReleasedPage(void *context, uint64_t virtual, uint64_t physical, uint64_t size) {
    (void)virtual;
    const struct HalfFree *half = context;
    half->freeLeaf(half->context, physical, size);
}

// At once: no core has the root loaded.
static void freeReleasedTable(void *context, uint64_t virtual, uint64_t physical) {
    (void)virtual;
    const struct HalfFree *half = context;
    half->memory->free(half->memory->context, physical);
}

void pageTableFreeUserHalf(const struct PageTableMemory *memory, uint64_t root, PageLeafFree *freeLeaf, void *context) {
    const struct HalfFree half = {.memory = memory, .freeLeaf = freeLeaf, .context = context};
    const struct PageRelease release = {.page = freeReleasedPage, .table = freeReleasedTable, .context = (void *)&half};
    pageTableRelease(memory, root, 0, USER_HALF_END, 0, USER_HALF_END, &release);
}

int pageTableTranslate(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual,
                       struct PageTranslation *translation) {
    if (!pageIsCanonical(virtual)) {
        return -EFAULT;
    }
    uint64_t table = root;
    for (unsigned level = 0; level < PAGE_LEVELS; level++) {
        uint64_t entry = tableAt(memory, table)[indexAt(virtual, level)];
        if ((entry & PAGE_PRESENT) == 0) {
            return -EFAULT;
        }
        bool leaf = level == LEVEL_4K || (level != 0 && (entry & PAGE_HUGE) != 0);
        if (!leaf) {
            table = entry & PAGE_ADDRESS_MASK;
            continue;
        }
        // A huge page's address is aligned to its size; the bits below it, bit 12 among them, are flags (PAT).
        uint64_t pageSize = pageSizeAt(level);
        uint64_t addressBits = PAGE_ADDRESS_MASK & ~(pageSize - 1);
        *translation = (struct PageTranslation){
            .physical = (entry & addressBits) + (virtual & (pageSize - 1)),
            .pageSize = pageSize,
            .flags = entry & ~addressBits,
        };
        return 0;
    }
    return -EFAULT;
}
