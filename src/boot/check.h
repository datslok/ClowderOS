// Checks of the hand-over once copied (docs/research/BOOT.md): the loader's promises, checked, since a broken one is
// a loader bug, cheap to find at boot. On our own types, so they hold whichever loader booted the kernel.
#pragma once

#include "boot/boot.h"

// Drops empty memory map entries, then checks what is left: 0, -EINVAL for a malformed map (unsorted, wrapping past
// the top of the address space, a usable or loader-reclaimable entry not whole pages or overlapping another entry),
// -ENOMEM for no usable memory.
int bootCheck(struct BootInfo *info);
