// Limine's answers gathered in one place, so their copy into our boot information is tested with made-up answers on
// Windows (tests/boot_copy_test.c). It includes Limine's header: only src/boot/ and that test include it.
#pragma once

#include <limine.h>

#include "boot/boot.h"

// Each is null when Limine could not answer.
struct LimineAnswers {
    bool revisionSupported;
    const struct limine_memmap_response *memoryMap;
    const struct limine_hhdm_response *directMap;
    const struct limine_executable_address_response *kernelAddress;
    const struct limine_framebuffer_response *framebuffers;
    const struct limine_executable_cmdline_response *commandLine;
    const struct limine_executable_file_response *executableFile;
    const struct limine_rsdp_response *rsdp;
    const struct limine_module_response *modules;
    // Where the kernel's first byte runs, as its own code sees it (arch/sections.h's kernelCodeStart): Limine's
    // kernel address must say the same.
    uint64_t kernelRunsAt;
};

// Copies the answers into info, then checks it (boot/check.h): 0, or bootCheck's error, or -EOPNOTSUPP for an
// unsupported revision, -ENODATA for a missing memory map, direct map or kernel address, -E2BIG for a memory map past
// its roof (a long command line is cut, not refused). No framebuffer is no error, nor a kernel file without readable
// symbols.
int limineCopy(const struct LimineAnswers *answers, struct BootInfo *info);
