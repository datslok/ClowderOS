#include "proc/kernel_vdso.h"

#include "arch/sections.h"
#include "time/clock_page.h"

// proc/vdso_image.S.
extern const char vdsoImageStart[];
extern const char vdsoImageEnd[];

RO_AFTER_INIT static struct ExecVdso kernelVdso;

const struct ExecVdso *vdsoStart(const struct AddressSpaceMemory *spaces) {
    uint64_t toPhysical = spaces->kernelImage.base - (uintptr_t)kernelCodeStart;
    kernelVdso = (struct ExecVdso){
        .data =
            {
                .name = "[vvar]",
                .physical = (uintptr_t)&kernelClockPage + toPhysical,
                .size = sizeof kernelClockPage,
                .flags = REGION_READ | REGION_DONT_DUMP,
                .mayHave = REGION_READ,
            },
        .code =
            {
                .name = "[vdso]",
                .physical = (uintptr_t)vdsoImageStart + toPhysical,
                .size = (uint64_t)(vdsoImageEnd - vdsoImageStart),
                .flags = REGION_READ | REGION_EXEC,
                // Writable, the program gets a copy of its own: a debugger's breakpoints.
                .mayHave = REGION_ACCESS,
            },
    };
    return &kernelVdso;
}
