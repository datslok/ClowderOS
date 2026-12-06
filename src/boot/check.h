// Checks of the hand-over once copied (docs/research/BOOT.md): the loader's promises, checked, since a broken one is
// a loader bug, cheap to find at boot. On our own types, so they hold whichever loader booted the kernel.
#pragma once

#include "boot/boot.h"

// Each check that fails sets info->refusal (bootCheckFramebuffer, info->screenRefusal) to why, in plain words.

// Records why the hand-over is refused and returns error, so a failing check is one line.
int bootRefuse(struct BootInfo *info, int error, const char *reason);

// Drops empty memory map entries, then checks what is left: 0, -EINVAL for a malformed map (unsorted, wrapping past
// the top of the address space, a usable or loader-reclaimable entry not whole pages or overlapping another entry),
// -ENOMEM for no usable memory.
int bootCheckMemoryMap(struct BootInfo *info);

// 0, or -EFAULT when the kernel is not at its link address, its physical base not on a page or not in a kernel region.
int bootCheckKernel(struct BootInfo *info);

// Whether [base, base + size) lies inside one region of the kernel and modules, so no part of it is handed out.
bool bootInKernelRegion(const struct BootInfo *info, uint64_t base, uint64_t size);

// 0, or -EFAULT when the direct map's offset is not in the top half or not on a page.
int bootCheckDirectMap(struct BootInfo *info);

// Clears hasFramebuffer when the screen cannot be drawn on: not RGB at 32 bits a pixel, no address, rows narrower
// than the picture, a colour outside its pixel, or a size (pitch * height) or end that wraps. No screen is no
// reason to stop.
void bootCheckFramebuffer(struct BootInfo *info);

// Every check, the memory map's first: 0 or the first one's error.
int bootCheck(struct BootInfo *info);
