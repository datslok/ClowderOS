#include "mm/address_space.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "lib/memory.h"

// Linux's stack_guard_gap= takes pages, 256 by default (1 MiB). Linux's vm.mmap_min_addr is a sysctl, set on the
// command line as sysctl.vm.mmap_min_addr= since 5.8; its own default is 4 KiB (CONFIG_DEFAULT_MMAP_MIN_ADDR), the
// 64 KiB here what Debian, Fedora and Ubuntu set, as Linux's Kconfig help advises for x86.
static int stackGuardGapPages = 256;
static uint64_t mmapMinAddress = 64 * 1024;

static const struct Setting ADDRESS_SPACE_SETTINGS[] = {
    {.name = "stack_guard_gap",
     .type = SETTING_INTEGER,
     .variable = &stackGuardGapPages,
     .minimum = 0,
     .maximum = INT32_MAX},
    {.name = "sysctl.vm.mmap_min_addr", .type = SETTING_SIZE, .variable = &mmapMinAddress, .maximum = USER_SPACE_END},
};
const struct SettingsTable addressSpaceSettings = SETTINGS_TABLE(ADDRESS_SPACE_SETTINGS);

uint64_t addressSpaceStackGuardGap(void) {
    return (uint64_t)stackGuardGapPages * PAGE_SIZE;
}

uint64_t addressSpaceMmapMinAddress(void) {
    return mmapMinAddress;
}

int addressSpaceCreate(const struct AddressSpaceMemory *memory, struct AddressSpace **space) {
    struct AddressSpace *made = memory->allocate(memory->context);
    if (made == nullptr) {
        return -ENOMEM;
    }
    int error = pageTableCreate(memory->tables, &made->root);
    if (error != 0) {
        memory->free(memory->context, made);
        return error;
    }
    pageTableCopyKernelHalf(memory->tables, memory->kernelRoot, made->root);
    made->memory = memory;
    made->regions = (struct RbTree){};
    rwsemInit(&made->mmapLock);
    refcountInit(&made->references, 1);
    *space = made;
    return 0;
}

static bool userRangeIsValid(uint64_t virtual, uint64_t size) {
    return (virtual | size) % PAGE_SIZE == 0 && size != 0 && virtual < USER_SPACE_END &&
           size <= USER_SPACE_END - virtual;
}

int addressSpaceMapZeroed(struct AddressSpace *space, uint64_t virtual, uint64_t size, uint64_t rights) {
    if (!userRangeIsValid(virtual, size) || (rights & ~(PAGE_WRITE | PAGE_NO_EXECUTE)) != 0) {
        return -EINVAL;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    for (uint64_t offset = 0; offset < size; offset += PAGE_SIZE) {
        uint64_t physical = 0;
        int error = memory->pages->allocate(memory->pages->context, &physical);
        if (error != 0) {
            return error;
        }
        error = pageTableMap(memory->tables, space->root, virtual + offset, physical, PAGE_SIZE, rights | PAGE_USER,
                             PAGE_SIZE);
        if (error != 0) {
            memory->pages->free(memory->pages->context, physical);
            return error;
        }
    }
    return 0;
}

int addressSpaceCopyIn(struct AddressSpace *space, uint64_t virtual, const void *bytes, uint64_t size) {
    if (virtual >= USER_SPACE_END || size > USER_SPACE_END - virtual) {
        return -EFAULT;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    const unsigned char *from = bytes;
    while (size > 0) {
        struct PageTranslation translation = {};
        if (pageTableTranslate(memory->tables, space->root, virtual, &translation) != 0 ||
            (translation.flags & PAGE_USER) == 0) {
            return -EFAULT;
        }
        // Only 4 KiB pages are mapped for user code (addressSpaceMapZeroed).
        uint64_t offset = virtual % PAGE_SIZE;
        uint64_t piece = PAGE_SIZE - offset < size ? PAGE_SIZE - offset : size;
        unsigned char *page = memory->pages->reach(memory->pages->context, translation.physical - offset);
        memcpy(page + offset, from, piece);
        from += piece;
        virtual += piece;
        size -= piece;
    }
    return 0;
}

static struct Region *regionOf(struct RbNode *node) {
    return RB_ENTRY(node, struct Region, node);
}

// find_vma's walk: the lowest region ending above address.
static struct Region *findRegion(const struct RbTree *regions, uint64_t address) {
    struct Region *found = nullptr;
    for (struct RbNode *node = regions->root; node != nullptr;) {
        struct Region *region = regionOf(node);
        if (region->end > address) {
            found = region;
            if (region->start <= address) {
                break;
            }
            node = node->left;
        } else {
            node = node->right;
        }
    }
    return found;
}

const struct Region *addressSpaceFindRegion(const struct AddressSpace *space, uint64_t address) {
    return findRegion(&space->regions, address);
}

static constexpr enum RegionFlags REGION_FLAGS = REGION_READ | REGION_WRITE | REGION_EXEC | REGION_GROWS_DOWN;
// Linux's VM_ACCESS_FLAGS: a region without any is PROT_NONE.
static constexpr enum RegionFlags REGION_ACCESS = REGION_READ | REGION_WRITE | REGION_EXEC;

// expand_downwards and acct_stack_growth: region, growing down, takes the page holding address. Only the start moves,
// and no region lies between, so the tree's order holds. Linux's RLIMIT_AS, mlock and overcommit checks come with
// those limits.
static bool growStack(struct AddressSpace *space, struct Region *region, uint64_t address) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t start = address & ~(PAGE_SIZE - 1);
    if ((region->flags & REGION_GROWS_DOWN) == 0 || start < memory->mmapMinAddress) {
        return false;
    }
    struct RbNode *before = rbPrevious(&region->node);
    if (before != nullptr) {
        const struct Region *below = regionOf(before);
        if ((below->flags & REGION_GROWS_DOWN) == 0 && (below->flags & REGION_ACCESS) != 0 &&
            start - below->end < memory->stackGuardGap) {
            return false;
        }
    }
    if (region->end - start > space->stackLimit) {
        return false;
    }
    region->start = start;
    return true;
}

// Linux's access_error, without its shadow stack and SGX bits, which nothing enables. No look at REGION_EXEC, as
// Linux: a fetch from a region without it maps a page without execute rights, and faults again on it, present.
static bool accessError(uint64_t errorCode, const struct Region *region) {
    if ((errorCode & PAGE_FAULT_KEY) != 0) {
        return true;
    }
    if ((errorCode & PAGE_FAULT_WRITE) != 0) {
        return (region->flags & REGION_WRITE) == 0;
    }
    if ((errorCode & PAGE_FAULT_PROTECTION) != 0) {
        return true;
    }
    return (region->flags & REGION_ACCESS) == 0;
}

// A new zeroed page at page: FAULT_HANDLED, or FAULT_OUT_OF_MEMORY with nothing mapped (tables made stay).
static enum AddressSpaceFault mapNewPage(struct AddressSpace *space, uint64_t page, uint64_t rights) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t physical = 0;
    if (memory->pages->allocate(memory->pages->context, &physical) != 0) {
        return FAULT_OUT_OF_MEMORY;
    }
    if (pageTableMap(memory->tables, space->root, page, physical, PAGE_SIZE, rights, PAGE_SIZE) != 0) {
        memory->pages->free(memory->pages->context, physical);
        return FAULT_OUT_OF_MEMORY;
    }
    return FAULT_HANDLED;
}

// wp_page_copy from the zero page: a zeroed page, so nothing to copy. The page is had first, so running out leaves
// the zero page mapped; the old entry is flushed here, and the generation raised after the entry changed (release),
// for the cores that kept the space loaded.
static enum AddressSpaceFault replaceZeroPage(struct AddressSpace *space, uint64_t page, uint64_t rights) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t physical = 0;
    if (memory->pages->allocate(memory->pages->context, &physical) != 0) {
        return FAULT_OUT_OF_MEMORY;
    }
    // Neither can fail: the page is mapped, 4 KiB, its tables there.
    pageTableUnmap(memory->tables, space->root, page, PAGE_SIZE);
    pageTableMap(memory->tables, space->root, page, physical, PAGE_SIZE, rights, PAGE_SIZE);
    memory->flushPage(memory->context, page);
    __atomic_add_fetch(&space->tlbGeneration, 1, __ATOMIC_RELEASE);
    return FAULT_HANDLED;
}

// handle_mm_fault for anonymous memory: do_anonymous_page where nothing is mapped, do_wp_page on the zero page; a
// page already as the access needs was a stale TLB entry. Rights from the region's flags.
static enum AddressSpaceFault mapPage(struct AddressSpace *space, const struct Region *region, uint64_t address,
                                      uint64_t errorCode) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t page = address & ~(PAGE_SIZE - 1);
    bool write = (errorCode & PAGE_FAULT_WRITE) != 0;
    uint64_t rights = PAGE_USER | ((region->flags & REGION_EXEC) != 0 ? 0 : PAGE_NO_EXECUTE);
    uint64_t writable = (region->flags & REGION_WRITE) != 0 ? PAGE_WRITE : 0;
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, page, &translation) != 0) {
        if (!write) {
            int error = pageTableMap(memory->tables, space->root, page, memory->zeroPage, PAGE_SIZE, rights, PAGE_SIZE);
            return error == 0 ? FAULT_HANDLED : FAULT_OUT_OF_MEMORY;
        }
        return mapNewPage(space, page, rights | writable);
    }
    if (write && (translation.flags & PAGE_WRITE) == 0 && translation.physical == memory->zeroPage) {
        return replaceZeroPage(space, page, rights | writable);
    }
    return FAULT_HANDLED;
}

enum AddressSpaceFault addressSpaceFault(struct AddressSpace *space, uint64_t address, uint64_t errorCode) {
    // No region reaches USER_SPACE_END, so nothing is found at or past it.
    const struct Region *region = findRegion(&space->regions, address);
    if (region == nullptr) {
        return FAULT_MAP_ERROR;
    }
    if (region->start > address) {
        return (region->flags & REGION_GROWS_DOWN) != 0 ? FAULT_GROW_STACK : FAULT_MAP_ERROR;
    }
    if (accessError(errorCode, region)) {
        return FAULT_ACCESS_ERROR;
    }
    return mapPage(space, region, address, errorCode);
}

// The regions looked up again, as they may have changed while the lock was let go for the write lock.
bool addressSpaceGrowStack(struct AddressSpace *space, uint64_t address) {
    struct Region *region = findRegion(&space->regions, address);
    return region != nullptr && (region->start <= address || growStack(space, region, address));
}

int addressSpaceAddRegion(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags) {
    if (!userRangeIsValid(start, size) || (flags & ~REGION_FLAGS) != 0) {
        return -EINVAL;
    }
    uint64_t end = start + size;
    const struct Region *above = findRegion(&space->regions, start);
    if (above != nullptr && above->start < end) {
        return -EEXIST;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    struct Region *region = memory->allocateRegion(memory->context);
    if (region == nullptr) {
        return -ENOMEM;
    }
    *region = (struct Region){.start = start, .end = end, .flags = flags};
    // No region overlaps, so comparing starts places it.
    struct RbNode *parent = nullptr;
    struct RbNode **link = &space->regions.root;
    while (*link != nullptr) {
        parent = *link;
        link = start < regionOf(parent)->start ? &parent->left : &parent->right;
    }
    rbInsert(&space->regions, &region->node, parent, link, nullptr);
    return 0;
}

// Every record given back children first, as Linux's rbtree_postorder_for_each_entry_safe, so no walk reads a freed
// node: a leaf is cut from its parent, freed, and the walk goes on from the parent. No erase, no rebalancing; O(n).
static void freeRegions(struct AddressSpace *space) {
    const struct AddressSpaceMemory *memory = space->memory;
    struct RbNode *node = space->regions.root;
    while (node != nullptr) {
        if (node->left != nullptr || node->right != nullptr) {
            node = node->left != nullptr ? node->left : node->right;
            continue;
        }
        struct RbNode *parent = rbParent(node);
        if (parent != nullptr) {
            *(parent->left == node ? &parent->left : &parent->right) = nullptr;
        }
        memory->freeRegion(memory->context, regionOf(node));
        node = parent;
    }
    space->regions = (struct RbTree){};
}

static void report(struct AddressSpace *space, enum RefcountResult result) {
    const struct AddressSpaceMemory *memory = space->memory;
    memory->referenceBroken(memory->context, space, refcountProblem(result));
}

void addressSpaceGet(struct AddressSpace *space) {
    enum RefcountResult result = refcountGet(&space->references);
    if (result != REFCOUNT_HELD) {
        report(space, result);
    }
}

// Only 4 KiB pages are mapped (addressSpaceMapZeroed, addressSpaceFault), each one page from pages but the zero page,
// every space's.
static void freeUserPage(void *context, uint64_t physical, uint64_t size) {
    (void)size;
    const struct AddressSpaceMemory *memory = context;
    if (physical != memory->zeroPage) {
        memory->pages->free(memory->pages->context, physical);
    }
}

void addressSpacePut(struct AddressSpace *space) {
    enum RefcountResult result = refcountPut(&space->references);
    if (result != REFCOUNT_LAST) {
        if (result != REFCOUNT_HELD) {
            report(space, result);
        }
        return;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    freeRegions(space);
    pageTableFreeUserHalf(memory->tables, space->root, freeUserPage, (void *)memory);
    memory->tables->free(memory->tables->context, space->root);
    memory->free(memory->context, space);
}
