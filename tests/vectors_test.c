#include "irq/vectors.h"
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
