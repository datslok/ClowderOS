// A page fault on user memory under its space's lock, Linux's lock_mm_and_find_vma around handle_mm_fault
// (mm/memory.c v6.12, docs/research/FAULTS.md): the lock held for reading for the lookup and the page, let go and taken
// for writing only to grow a stack (no upgrade in place, as Linux 6.12 has none), the regions then looked up again,
// the lock downgraded for the page. Pure but for the sleeping lock (sched/rwsem.h), so the Windows tests run it.
#pragma once

#include "mm/address_space.h"

// The fault at address with the page fault's error code, in space; called with preemption on. mayWait says the fault
// may sleep for the lock: from user mode, or from kernel code with an exception table entry (a copy from user
// memory). Else, as Linux's get_mmap_lock_carefully, a fault that finds the lock taken, or needs it for writing,
// fails as FAULT_MAP_ERROR rather than wait on a lock its own code may hold: a kernel bug oopses instead of hanging.
// Never FAULT_GROW_STACK. One handled counts for the running thread (Linux's mm_account_fault): as a minor fault, as
// none waits for a disk yet. Cost: addressSpaceFault's, twice and the growth when a stack grows.
enum AddressSpaceFault faultUserMemory(struct AddressSpace *space, uint64_t address, uint64_t errorCode, bool mayWait);
