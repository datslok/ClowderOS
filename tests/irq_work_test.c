// Work queued from any context and run later from an interrupt (irq/work.h), Linux's irq_work.
#include "irq/work.h"
#include "test.h"

static unsigned runs[3];

static void countRun(struct IrqWork *work) {
    runs[work - (struct IrqWork *)work->context]++;
}

// The interrupt is raised only by the push that finds the list empty: one self-IPI for any number of works, as
// Linux's llist_add returning true.
TEST(onlyThePushOntoAnEmptyListRaises) {
    struct IrqWorkList list = {};
    struct IrqWork works[2] = {{.run = countRun, .context = works}, {.run = countRun, .context = works}};
    CHECK(irqWorkPush(&list, &works[0]));
    CHECK(!irqWorkPush(&list, &works[1]));
}

// A work already waiting is not pushed twice: it runs once.
TEST(aQueuedWorkIsNotQueuedTwice) {
    struct IrqWorkList list = {};
    struct IrqWork works[1] = {{.run = countRun, .context = works}};
    runs[0] = 0;
    CHECK(irqWorkPush(&list, &works[0]));
    CHECK(!irqWorkPush(&list, &works[0]));
    irqWorkRunList(&list);
    CHECK_EQUAL(runs[0], 1u);
    irqWorkRunList(&list);
    CHECK_EQUAL(runs[0], 1u);
}

// Each queued work runs once and may be queued again, from its own run too: then it runs at the next interrupt.
static struct IrqWorkList requeueList;
static void requeueOnce(struct IrqWork *work) {
    countRun(work);
    if (runs[2] == 1) {
        CHECK(irqWorkPush(&requeueList, work));
    }
}

TEST(aWorkRunsOnceAndMayQueueItselfAgain) {
    struct IrqWork works[3] = {{.run = countRun, .context = works},
                               {.run = countRun, .context = works},
                               {.run = requeueOnce, .context = works}};
    runs[0] = runs[1] = runs[2] = 0;
    for (unsigned index = 0; index < 3; index++) {
        irqWorkPush(&requeueList, &works[index]);
    }
    irqWorkRunList(&requeueList);
    CHECK_EQUAL(runs[0], 1u);
    CHECK_EQUAL(runs[1], 1u);
    CHECK_EQUAL(runs[2], 1u);
    irqWorkRunList(&requeueList);
    CHECK_EQUAL(runs[0], 1u);
    CHECK_EQUAL(runs[2], 2u);
    CHECK(requeueList.head == nullptr);
}
