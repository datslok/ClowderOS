// The kernel's threads (sched/thread.h) on each core's own run queue: stacks from vmalloc with their guard page,
// threads from kmalloc, the running thread's stack watched for guard hits, other cores kicked by VECTOR_RESCHEDULE.
// Kernel glue, not built into the Windows tests. Once every core is up, a woken thread may move to another core
// (sched/place.h). currentThread is sched/thread.h's.
#pragma once

#include "sched/thread.h"
#include "settings/settings.h"

// sched_base_slice_ns=: EEVDF's base slice on every core, as given, from 100 us to 100 ms; else scaled by the cores
// (fairBaseSlice).
extern const struct SettingsTable schedSettings;

// This core's context, on its boot or start stack, adopted as its idle thread, Linux's "swapper/N". Once vmalloc and
// kmalloc run and the stack is watched (irq/exceptions.h): its bounds come from there. The boot core's first.
void schedStartCore(void);

// Once every core is up, on the boot core, Linux's sched_init_smp: which cores share a core and a last-level cache,
// each queue told its cache; logs the counts.
void schedStartCores(void);

// A thread that will run function(argument), then exit, on this core or on core (once that core has started its
// scheduler), with an ID of its own; nullptr when memory or IDs run out or the core has none. Not run until
// threadWakeNew, as Linux's kthread_create and kthread_create_on_cpu: the first starts here and may move when it wakes
// (sched/place.h), the second is bound to its core.
struct Thread *threadCreate(ThreadFunction *function, void *argument, const char *name);
struct Thread *threadCreateOn(unsigned core, ThreadFunction *function, void *argument, const char *name);

// A new thread ready on its core, behind those ready already, Linux's wake_up_new_task. Sleeping threads are woken by
// threadWakeUp (sched/thread.h). From here on threadFind finds it.
void threadWakeNew(struct Thread *thread);

// The thread with this ID, from its threadWakeNew to its exit, held for the caller (threadPut); nullptr for none.
struct Thread *threadFind(uint32_t id);

// The kernel's leaveCores (mm/address_space.h): runQueueLeaveSpace on this core, then on each other core marked in the
// space, waited for. Interrupts on; the kernel panics otherwise, as a core left pointing at freed tables would be
// a hole.
void schedLeaveSpace(struct AddressSpace *space);

// The other cores' part of the kernel's flush for freed tables (mm/address_space.h): runQueueTablesFreed on each other
// core marked in space, waited for, so none is left pointing at the tables. Nothing when no other core is marked, as
// on a quiet machine; interrupts on otherwise, and the kernel panics without.
void schedTablesFreed(struct AddressSpace *space, uint64_t generation);

// The scheduler's part of a core's idle loop, Linux's do_idle and the softirq after a kick: a balance for the idle
// cores, if this core was kicked for one (sched/nohz.h). From the idle thread, interrupts off, before it halts.
void schedIdle(void);

// Whether this core runs only its idle thread, none ready.
bool schedOnlyIdle(void);

// This core's EEVDF base slice, and whether its slice timer is armed: for the boot's checks.
uint64_t schedBaseSlice(void);
bool schedSliceArmed(void);

// Whether core, any one online, runs its idle thread with nothing queued or on its way, for the boot's checks; once
// every core is up.
bool schedIdleOn(unsigned core);

// Core's wakes so far, for the boot's checks; zeros for a core without a queue.
struct RunQueueWakes schedWakes(unsigned core);

// Times core dropped its branch guesses between programs, the same way.
uint64_t schedGuessDrops(unsigned core);
