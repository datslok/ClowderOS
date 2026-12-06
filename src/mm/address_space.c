#include "mm/address_space.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "lib/memory.h"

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

// Only 4 KiB pages are mapped (addressSpaceMapZeroed), each one page from pages.
static void freeUserPage(void *context, uint64_t physical, uint64_t size) {
    (void)size;
    const struct PageTableMemory *pages = context;
    pages->free(pages->context, physical);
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
    pageTableFreeUserHalf(memory->tables, space->root, freeUserPage, (void *)memory->pages);
    memory->tables->free(memory->tables->context, space->root);
    memory->free(memory->context, space);
}
