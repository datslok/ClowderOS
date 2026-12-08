// The registers behind the defences between programs (speculation/wishes.h), on this core; kernel glue, not built into
// the Windows tests.
#pragma once

#include "sched/topology.h"
#include "speculation/wishes.h"

#include <stdint.h>

// LS_CFG as the firmware left it, where it holds the store bypass switch (STORE_BYPASS_BY_LS_CFG): set at boot.
extern uint64_t wishesLsCfgBase;

// The store bypass switch of AMD CPUs that have it outside IA32_SPEC_CTRL; nothing on others.
void wishesWriteStoreBypass(bool off);

// Once the cores' places are known, before any user thread: room for what two threads of a core share.
void wishesStartCores(const struct SchedTopology *topology, unsigned possible);

// This core's registers as the thread about to run wishes them. Interrupts off.
void wishesApply(const struct SpeculationWishes *wishes);

// IBPB: every branch guess this core made so far dropped, on a CPU that has it.
void wishesDropGuesses(void);
