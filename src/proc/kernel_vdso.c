#include "proc/kernel_vdso.h"

#include "arch/sections.h"
#include "lib/elf.h"
#include "lib/memory.h"
#include "log/panic.h"
#include "mm/layout.h"
#include "random/kernel_random.h"
#include "time/clock_page.h"

// proc/vdso_image.S.
extern const char vdsoImageStart[];
extern const char vdsoImageEnd[];

RO_AFTER_INIT static struct ExecVdso kernelVdso;

// RDPID written over the LSL at the image's entry point (vdso/getcpu.S), so no call tests a flag: Linux's alternative
// in its vdso_read_cpunode. Through the direct map, as the image is read-only; before any program runs it.
static void readCoreByRdpid(uint64_t physical) {
    static constexpr uint8_t LSL_EAX[] = {0x40, 0x0f, 0x03, 0xc0};
    static constexpr uint8_t RDPID_RAX[] = {0xf3, 0x0f, 0xc7, 0xf8};
    static_assert(sizeof(LSL_EAX) == sizeof(RDPID_RAX));
    uint8_t *image = directMapAddress(physical);
    uint64_t size = (uint64_t)(vdsoImageEnd - vdsoImageStart);
    struct ElfHeader header;
    if (elfCheckHeader(image, size, &header) != 0 || header.entry > size - sizeof(LSL_EAX) ||
        memcmp(image + header.entry, LSL_EAX, sizeof(LSL_EAX)) != 0) {
        panic("the vDSO's entry point is not where it reads the core's number");
    }
    memcpy(image + header.entry, RDPID_RAX, sizeof(RDPID_RAX));
}

const struct ExecVdso *vdsoStart(const struct AddressSpaceMemory *spaces, bool rdpid) {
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
    if (rdpid) {
        readCoreByRdpid(kernelVdso.code.physical);
    }
    kernelRandomShowGeneration(&kernelClockPage.randomGeneration);
    return &kernelVdso;
}
