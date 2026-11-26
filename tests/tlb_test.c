#include "arch/paging.h"
#include "mm/layout.h"
#include "mm/tlb.h"
#include "test.h"

static constexpr unsigned MOST_PAGES = 64;

static uint64_t flushedPages[MOST_PAGES];
static unsigned flushedPageCount;
static unsigned flushedAllCount;

static void flushPage(void *context, uint64_t virtual) {
    (void)context;
    REQUIRE(flushedPageCount < MOST_PAGES);
    flushedPages[flushedPageCount++] = virtual;
}

static void flushAll(void *context) {
    (void)context;
    flushedAllCount++;
}

static const struct TlbOps ops = {.flushPage = flushPage, .flushAll = flushAll};

static void flush(uint64_t start, uint64_t size) {
    flushedPageCount = 0;
    flushedAllCount = 0;
    tlbFlushKernelRange(&ops, start, size);
}

TEST(upToTheCeilingEachPageIsFlushed) {
    flush(VMALLOC_START, TLB_SINGLE_PAGE_FLUSH_CEILING * PAGE_SIZE);
    CHECK_EQUAL(flushedAllCount, 0u);
    REQUIRE_EQUAL(flushedPageCount, TLB_SINGLE_PAGE_FLUSH_CEILING);
    for (unsigned index = 0; index < flushedPageCount; index++) {
        CHECK_EQUAL(flushedPages[index], VMALLOC_START + index * PAGE_SIZE);
    }
}

TEST(pastTheCeilingTheWholeTlbIsFlushed) {
    flush(VMALLOC_START, (TLB_SINGLE_PAGE_FLUSH_CEILING + 1) * PAGE_SIZE);
    CHECK_EQUAL(flushedAllCount, 1u);
    CHECK_EQUAL(flushedPageCount, 0u);
    flush(VMALLOC_START, PAGE_SIZE_2M);
    CHECK_EQUAL(flushedAllCount, 1u);
}

// Part of a page counts as the page; nothing for nothing.
TEST(aSizeIsRoundedUpToPages) {
    flush(VMALLOC_START, PAGE_SIZE + 1);
    CHECK_EQUAL(flushedPageCount, 2u);
    flush(VMALLOC_START, 0);
    CHECK_EQUAL(flushedPageCount + flushedAllCount, 0u);
}
