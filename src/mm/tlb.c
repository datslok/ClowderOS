#include "mm/tlb.h"

#include "arch/paging.h"

void tlbFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size) {
    uint64_t pages = size / PAGE_SIZE + (size % PAGE_SIZE != 0);
    if (pages > TLB_SINGLE_PAGE_FLUSH_CEILING) {
        ops->flushAll(ops->context);
        return;
    }
    for (uint64_t page = 0; page < pages; page++) {
        ops->flushPage(ops->context, start + page * PAGE_SIZE);
    }
}
