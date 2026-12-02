#include "irq/vectors.h"
#include "lib/errno.h"
#include "test.h"

static unsigned ran;
static unsigned unexpectedRan;

static void handler(struct InterruptFrame *) {
    ran++;
}

static void unexpected(struct InterruptFrame *) {
    unexpectedRan++;
}

static void reset(void) {
    ran = 0;
    unexpectedRan = 0;
    irqSetUnexpected(nullptr);
    irqSetHandler(0x40, nullptr);
}

TEST(irqRunsAVectorsHandler) {
    reset();
    irqSetHandler(0x40, handler);
    struct InterruptFrame frame = {.vector = 0x40};
    CHECK(irqDispatch(&frame));
    CHECK_EQUAL(ran, 1u);
    reset();
}

TEST(irqFallsBackToTheUnexpectedHandler) {
    reset();
    irqSetUnexpected(unexpected);
    struct InterruptFrame frame = {.vector = 0x41};
    CHECK(irqDispatch(&frame));
    CHECK_EQUAL(unexpectedRan, 1u);
    CHECK_EQUAL(ran, 0u);
    reset();
}

TEST(irqLeavesAVectorNothingAnswersToTheCaller) {
    reset();
    struct InterruptFrame frame = {.vector = 0x41};
    CHECK(!irqDispatch(&frame));
}

TEST(irqTakesNoHandlerForAnException) {
    reset();
    irqSetUnexpected(unexpected);
    irqSetHandler(14, handler);
    struct InterruptFrame frame = {.vector = 14};
    CHECK(irqDispatch(&frame));
    CHECK_EQUAL(ran, 0u);
    reset();
}

TEST(irqTakesAHandlerBack) {
    reset();
    irqSetHandler(0x40, handler);
    irqSetHandler(0x40, nullptr);
    struct InterruptFrame frame = {.vector = 0x40};
    CHECK(!irqDispatch(&frame));
    CHECK_EQUAL(ran, 0u);
}

TEST(vectorTakesTheLowestDeviceVector) {
    struct VectorMap map = {0};
    CHECK_EQUAL(vectorTake(&map, 1), VECTOR_FIRST_EXTERNAL);
    CHECK_EQUAL(vectorTake(&map, 1), VECTOR_FIRST_EXTERNAL + 1);
}

TEST(vectorGivesAVectorBack) {
    struct VectorMap map = {0};
    vectorTake(&map, 1);
    int second = vectorTake(&map, 1);
    vectorGive(&map, 1, VECTOR_FIRST_EXTERNAL);
    CHECK_EQUAL(vectorTake(&map, 1), VECTOR_FIRST_EXTERNAL);
    CHECK_EQUAL(vectorTake(&map, 1), second + 1);
}

TEST(vectorNeverHandsOutInt80OrASystemVector) {
    struct VectorMap map = {0};
    int vector;
    int count = 0;
    while ((vector = vectorTake(&map, 1)) >= 0) {
        CHECK(vector != VECTOR_IA32_SYSCALL);
        CHECK(vector >= VECTOR_FIRST_EXTERNAL && vector < VECTOR_FIRST_SYSTEM);
        count++;
    }
    CHECK_EQUAL(vector, -ENOSPC);
    CHECK_EQUAL(count, VECTOR_FIRST_SYSTEM - VECTOR_FIRST_EXTERNAL - 1);
}

// A level line's vector must be free on every core.
TEST(vectorTakesOneFreeInEveryMap) {
    struct VectorMap maps[2] = {0};
    vectorTake(&maps[0], 1);
    vectorTake(&maps[1], 1);
    vectorTake(&maps[1], 1);
    // 0x21 is free on the first core only.
    int vector = vectorTake(maps, 2);
    CHECK_EQUAL(vector, VECTOR_FIRST_EXTERNAL + 2);
    CHECK_EQUAL(vectorTake(&maps[0], 1), VECTOR_FIRST_EXTERNAL + 1);
    CHECK_EQUAL(vectorTake(&maps[1], 1), VECTOR_FIRST_EXTERNAL + 3);
}
