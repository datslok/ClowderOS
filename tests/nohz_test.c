// The kick to an idle core (sched/nohz.h) over queues of real threads on one Windows thread: the idle map, when an
// overloaded core kicks and which core, and the kicked core's balance for every idle core due one.
#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "balance_helpers.h"
#include "fake_core.h"
#include "fake_preempt.h"
#include "lib/bitmap.h"
#include "sched/nohz.h"
#include "test.h"

static bool marked(unsigned core) {
    return bitmapTest(cores.idleCores, core);
}

static void markIdle(unsigned core) {
    nohzEnterIdle(&queues[core]);
}

// Linux's nohz_balance_enter_idle: marked once, the machine's next balance brought forward to the core's own.
TEST(aCoreGoingIdleIsMarkedOnce) {
    startCores(PLAIN);
    cores.nextIdleBalance = 50 * SECOND;
    queues[3].balance.next = 20 * SECOND;
    markIdle(3);
    CHECK(marked(3) && queues[3].balance.idleMarked);
    CHECK_EQUAL(cores.nextIdleBalance, 20 * SECOND);
    bitmapClear(cores.idleCores, 3);
    queues[3].balance.next = 10 * SECOND;
    markIdle(3);
    CHECK(!marked(3));
    CHECK_EQUAL(cores.nextIdleBalance, 20 * SECOND);
    stopCores();
}

// Linux's nohz_balance_exit_idle at the core's own kick check.
TEST(theKickCheckUnmarksItsCore) {
    startCores(PLAIN);
    markIdle(1);
    fill(1, 1);
    nohzBalancerKick(&queues[1], clockNs);
    CHECK(!marked(1) && !queues[1].balance.idleMarked);
    stopCores();
}

// A core with a thread waiting kicks the first idle core, at most once a millisecond across the machine.
TEST(anOverloadedCoreKicksAnIdleCoreEachMillisecond) {
    startCores(PLAIN);
    markIdle(3);
    markIdle(5);
    fill(1, 2);
    nohzBalancerKick(&queues[1], clockNs);
    CHECK_EQUAL(kicksSent[3], 1u);
    CHECK_EQUAL(queues[3].kicks, RUN_QUEUE_KICK_BALANCE);
    CHECK_EQUAL(kicksSent[5], 0u);
    CHECK_EQUAL(cores.nextIdleBalance, clockNs + NOHZ_KICK_SPACING_NS);
    queues[3].kicks = 0;
    nohzBalancerKick(&queues[1], clockNs + NOHZ_KICK_SPACING_NS - 1);
    CHECK_EQUAL(kicksSent[3], 1u);
    nohzBalancerKick(&queues[1], clockNs + NOHZ_KICK_SPACING_NS);
    CHECK_EQUAL(kicksSent[3], 2u);
    stopCores();
}

// A core asked already is not interrupted again.
TEST(aCoreKickedAlreadyIsNotInterruptedAgain) {
    startCores(PLAIN);
    markIdle(3);
    fill(1, 2);
    nohzBalancerKick(&queues[1], clockNs);
    nohzBalancerKick(&queues[1], clockNs + SECOND);
    CHECK_EQUAL(kicksSent[3], 1u);
    stopCores();
}

TEST(aCoreWithoutAThreadWaitingKicksNone) {
    startCores(PLAIN);
    markIdle(3);
    fill(1, 1);
    nohzBalancerKick(&queues[1], clockNs);
    CHECK_EQUAL(kicksSent[3], 0u);
    stopCores();
}

// A core marked idle may be busy by now: it is not kicked.
TEST(noCoreIdleNoKick) {
    startCores(PLAIN);
    fill(1, 2);
    nohzBalancerKick(&queues[1], clockNs);
    markIdle(3);
    fill(3, 1);
    nohzBalancerKick(&queues[1], clockNs + SECOND);
    CHECK_EQUAL(kicksSent[3], 0u);
    stopCores();
}

// Linux's find_new_ilb: a core whose threads are all idle first, so the balance takes no busy core's sibling.
TEST(aWhollyIdleCoreIsKickedBeforeAnIdleThread) {
    startCores(TWO_CACHES);
    markIdle(0);
    markIdle(1);
    markIdle(5);
    fill(4, 1);
    fill(2, 2);
    nohzBalancerKick(&queues[2], clockNs);
    CHECK_EQUAL(kicksSent[0], 0u);
    CHECK_EQUAL(kicksSent[1], 1u);
    stopCores();
}

TEST(withNoWhollyIdleCoreTheFirstIdleThreadIsKicked) {
    startCores(TWO_CACHES);
    markIdle(0);
    markIdle(1);
    fill(4, 1);
    fill(5, 1);
    fill(2, 2);
    nohzBalancerKick(&queues[2], clockNs);
    CHECK_EQUAL(kicksSent[0], 1u);
    stopCores();
}

// The slice timer's expiry is where an overloaded core looks.
TEST(theSliceTimersExpiryKicks) {
    startCores(PLAIN);
    markIdle(3);
    fill(1, 2);
    runQueueSliceExpired(&queues[1]);
    CHECK_EQUAL(kicksSent[3], 1u);
    stopCores();
}

// Linux's nohz_csd_func: the kick's interrupt marks the balance for an idle core's idle loop; a core busy by then
// drops it.
TEST(theKickMarksTheBalanceOnlyOnAnIdleCore) {
    startCores(PLAIN);
    queues[3].kicks = RUN_QUEUE_KICK_BALANCE;
    runQueueKicked(&queues[3]);
    CHECK(queues[3].balance.kicked);
    fill(4, 1);
    queues[4].kicks = RUN_QUEUE_KICK_BALANCE;
    runQueueKicked(&queues[4]);
    CHECK(!queues[4].balance.kicked);
    stopCores();
}

// The kicked core's idle loop: its balance, then interrupts off again.
static void idleLoopOn(unsigned core) {
    fakeCoreUseQueue(&queues[core]);
    queues[core].balance.kicked = true;
    nohzIdle(&queues[core]);
    CHECK(!fakeInterruptsOn);
    CHECK(!queues[core].balance.kicked);
}

// Linux's _nohz_idle_balance: every idle core due, from the one after the kicked core, the kicked one last; each takes
// half the difference from the busiest core (2 of 5, 1 of 3, then 1 of 2). The thread pulled to the kicked core runs as
// its idle loop lets preemption go; the others' cores are kicked to switch.
TEST(theKickedCoreBalancesEachIdleCoreItselfLast) {
    startCores(PLAIN);
    fill(1, 5);
    markIdle(0);
    markIdle(2);
    markIdle(3);
    idleLoopOn(0);
    CHECK_EQUAL(queues[2].fair.queued, 2u);
    CHECK_EQUAL(queues[3].fair.queued, 1u);
    CHECK_EQUAL(queues[0].fair.queued, 1u);
    CHECK_EQUAL(queues[1].fair.queued, 1u);
    CHECK_EQUAL(kicksSent[2], 1u);
    CHECK_EQUAL(kicksSent[3], 1u);
    CHECK_EQUAL(fakePreempt.schedules, 1u);
    CHECK_EQUAL(cores.nextIdleBalance, clockNs + 8 * MS);
    stopCores();
}

// A core not yet due is left, and the machine's next balance is the earliest due.
TEST(anIdleCoreNotDueIsLeft) {
    startCores(PLAIN);
    fill(1, 3);
    markIdle(0);
    markIdle(2);
    queues[2].balance.next = clockNs + 5 * MS;
    idleLoopOn(0);
    CHECK_EQUAL(queues[2].fair.queued, 0u);
    CHECK_EQUAL(queues[0].fair.queued, 1u);
    CHECK_EQUAL(cores.nextIdleBalance, clockNs + 5 * MS);
    stopCores();
}

// Linux: "if this CPU gets work to do, stop the load balancing work being done for other CPUs".
TEST(theBalanceStopsOnceTheKickedCoreHasAThread) {
    startCores(PLAIN);
    fill(1, 3);
    markIdle(2);
    markIdle(0);
    fill(0, 1);
    setNeedResched();
    cores.nextIdleBalance = 7;
    idleLoopOn(0);
    CHECK_EQUAL(queues[2].fair.queued, 0u);
    CHECK_EQUAL(cores.nextIdleBalance, 7ULL);
    stopCores();
}

// Without a kick the idle loop balances nothing.
TEST(anIdleLoopNotKickedBalancesNothing) {
    startCores(PLAIN);
    fill(1, 3);
    markIdle(0);
    fakeCoreUseQueue(&queues[0]);
    nohzIdle(&queues[0]);
    CHECK_EQUAL(queues[0].fair.queued, 0u);
    stopCores();
}
