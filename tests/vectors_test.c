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

// Two cores, each its own device handlers; the running core is fakeCore.
static struct IrqCoreHandlers coreTables[2];
static unsigned fakeCore;
static unsigned otherRan;

static unsigned runningCore(void) {
    return fakeCore;
}

static void otherHandler(struct InterruptFrame *) {
    otherRan++;
}

static void useTwoCores(void) {
    reset();
    otherRan = 0;
    coreTables[0] = (struct IrqCoreHandlers){0};
    coreTables[1] = (struct IrqCoreHandlers){0};
    irqUseCoreHandlers(coreTables, 2, runningCore);
}

static void dispatchOn(unsigned core, unsigned vector) {
    fakeCore = core;
    struct InterruptFrame frame = {.vector = vector};
    irqDispatch(&frame);
}

// Linux's vector_irq: CPU 0's 0x20 and CPU 1's 0x20 are two lines, each running its own handler.
TEST(irqRunsEachCoresOwnHandlerForOneVector) {
    useTwoCores();
    irqSetCoreHandler(0, 0x20, handler);
    irqSetCoreHandler(1, 0x20, otherHandler);
    dispatchOn(0, 0x20);
    dispatchOn(1, 0x20);
    CHECK_EQUAL(ran, 1u);
    CHECK_EQUAL(otherRan, 1u);
    irqUseCoreHandlers(nullptr, 0, nullptr);
}

// The bug the HPET's broadcast found: COM1's line given back on CPU 1 erased CPU 0's handler on the same vector.
// Once each core has its own, a device vector's shared handler is never run: no line's handler leaks across cores.
TEST(irqIgnoresTheSharedHandlerOfADeviceVector) {
    useTwoCores();
    irqSetUnexpected(unexpected);
    irqSetHandler(0x40, handler);
    dispatchOn(0, 0x40);
    CHECK_EQUAL(ran, 0u);
    CHECK_EQUAL(unexpectedRan, 1u);
    irqUseCoreHandlers(nullptr, 0, nullptr);
    reset();
}

TEST(irqGivingBackOneCoresHandlerLeavesTheOthers) {
    useTwoCores();
    irqSetUnexpected(unexpected);
    irqSetCoreHandler(0, 0x20, handler);
    irqSetCoreHandler(1, 0x20, otherHandler);
    irqSetCoreHandler(1, 0x20, nullptr);
    dispatchOn(0, 0x20);
    dispatchOn(1, 0x20);
    CHECK_EQUAL(ran, 1u);
    CHECK_EQUAL(otherRan, 0u);
    CHECK_EQUAL(unexpectedRan, 1u);
    irqUseCoreHandlers(nullptr, 0, nullptr);
    reset();
}

// System vectors mean the same on every core: one shared table; a core's own takes only device vectors.
TEST(irqKeepsSystemVectorsShared) {
    useTwoCores();
    irqSetCoreHandler(0, VECTOR_LOCAL_TIMER, otherHandler);
    irqSetCoreHandler(1, VECTOR_LOCAL_TIMER, otherHandler);
    // Past a table's end, 0xec would land in the next core's.
    CHECK(coreTables[1].handler[VECTOR_LOCAL_TIMER - VECTOR_FIRST_SYSTEM] == nullptr);
    irqSetHandler(VECTOR_LOCAL_TIMER, handler);
    dispatchOn(1, VECTOR_LOCAL_TIMER);
    CHECK_EQUAL(ran, 1u);
    CHECK_EQUAL(otherRan, 0u);
    irqSetHandler(VECTOR_LOCAL_TIMER, nullptr);
    irqUseCoreHandlers(nullptr, 0, nullptr);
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

// Linux's irq_matrix's choice: an edge line goes to the core with the most free device vectors.
TEST(anEdgeLineGoesToTheCoreWithTheMostFree) {
    struct VectorMap maps[3] = {0};
    const bool eligible[3] = {true, true, true};
    vectorTake(&maps[0], 1);
    vectorTake(&maps[0], 1);
    vectorTake(&maps[1], 1);
    size_t core = 99;
    CHECK_EQUAL(vectorTakeSpread(maps, eligible, 3, false, &core), VECTOR_FIRST_EXTERNAL);
    CHECK_EQUAL(core, 2u);
    CHECK_EQUAL(vectorFreeCount(&maps[2]), vectorFreeCount(&maps[1]));
}

// On a tie, the lowest-numbered core, as Linux's walk finds it first.
TEST(aTieGoesToTheLowestCore) {
    struct VectorMap maps[3] = {0};
    const bool eligible[3] = {true, true, true};
    vectorTake(&maps[0], 1);
    size_t core = 99;
    vectorTakeSpread(maps, eligible, 3, false, &core);
    CHECK_EQUAL(core, 1u);
}

// An edge line takes the lowest vector free on its own core, whatever the others hold.
TEST(anEdgeLineTakesItsOwnCoresLowestFree) {
    struct VectorMap maps[2] = {0};
    const bool eligible[2] = {true, true};
    vectorTake(&maps[0], 1);
    vectorTake(&maps[0], 1);
    vectorTake(&maps[0], 1);
    vectorTake(&maps[1], 1);
    size_t core = 99;
    CHECK_EQUAL(vectorTakeSpread(maps, eligible, 2, false, &core), VECTOR_FIRST_EXTERNAL + 1);
    CHECK_EQUAL(core, 1u);
    CHECK_EQUAL(vectorTake(&maps[0], 1), VECTOR_FIRST_EXTERNAL + 3);
}

// A core not online, or one the IOAPIC cannot name, is never chosen, however free.
TEST(anIneligibleCoreIsNeverChosen) {
    struct VectorMap maps[3] = {0};
    const bool eligible[3] = {true, true, false};
    vectorTake(&maps[0], 1);
    vectorTake(&maps[1], 1);
    vectorTake(&maps[1], 1);
    size_t core = 99;
    vectorTakeSpread(maps, eligible, 3, false, &core);
    CHECK_EQUAL(core, 0u);
}

// A level line's vector is free on every core, eligible or not, and taken on all; its core is still the freest.
TEST(aLevelLineTakesAVectorFreeOnEveryCore) {
    struct VectorMap maps[3] = {0};
    const bool eligible[3] = {true, true, false};
    vectorTake(&maps[0], 1);
    vectorTake(&maps[2], 1);
    vectorTake(&maps[2], 1);
    size_t core = 99;
    CHECK_EQUAL(vectorTakeSpread(maps, eligible, 3, true, &core), VECTOR_FIRST_EXTERNAL + 2);
    CHECK_EQUAL(core, 1u);
    CHECK_EQUAL(vectorTake(&maps[1], 1), VECTOR_FIRST_EXTERNAL);
    CHECK_EQUAL(vectorTake(&maps[2], 1), VECTOR_FIRST_EXTERNAL + 3);
}

// No core may take it: no vector.
TEST(noEligibleCoreIsNoSpace) {
    struct VectorMap maps[2] = {0};
    const bool eligible[2] = {false, false};
    size_t core = 99;
    CHECK_EQUAL(vectorTakeSpread(maps, eligible, 2, false, &core), -ENOSPC);
    CHECK_EQUAL(vectorFreeCount(&maps[0]), vectorFreeCount(&maps[1]));
}

// Device vectors 0x20 up to the system ones, int 0x80 never: 202 free on an empty map.
TEST(anEmptyMapHasEveryDeviceVectorFree) {
    struct VectorMap map = {0};
    CHECK_EQUAL(vectorFreeCount(&map), (unsigned)(VECTOR_FIRST_SYSTEM - VECTOR_FIRST_EXTERNAL - 1));
}

// The 8259s' vectors reserved on the boot core: none handed out, the free count 16 lower.
TEST(reservedVectorsAreNeverHandedOut) {
    struct VectorMap map = {0};
    vectorReserve(&map, VECTOR_ISA_FIRST, 16);
    CHECK_EQUAL(vectorFreeCount(&map), (unsigned)(VECTOR_FIRST_SYSTEM - VECTOR_FIRST_EXTERNAL - 1 - 16));
    int vector = 0;
    for (unsigned taken = 0; taken < VECTOR_ISA_FIRST - VECTOR_FIRST_EXTERNAL; taken++) {
        vector = vectorTake(&map, 1);
    }
    CHECK_EQUAL(vector, VECTOR_ISA_FIRST - 1);
    CHECK_EQUAL(vectorTake(&map, 1), VECTOR_ISA_FIRST + 16);
}
