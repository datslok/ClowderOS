// Limine's answers copied into our own boot information (docs/architecture/boot.md): they live in memory the kernel
// reuses later, and the rest of the kernel never sees Limine's types.
#include "boot/limine_copy.h"

#include "lib/elf.h"

#include "boot/check.h"
#include "lib/errno.h"

// A type Limine adds later is kept away from, as Linux, FreeBSD and Managarm treat unknown types.
static enum BootMemoryType memoryType(uint64_t limineType) {
    switch (limineType) {
    case LIMINE_MEMMAP_USABLE:
        return BOOT_MEMORY_USABLE;
    case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
        return BOOT_MEMORY_ACPI_RECLAIMABLE;
    case LIMINE_MEMMAP_ACPI_NVS:
        return BOOT_MEMORY_ACPI_NVS;
    case LIMINE_MEMMAP_BAD_MEMORY:
        return BOOT_MEMORY_BAD;
    case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
        return BOOT_MEMORY_LOADER_RECLAIMABLE;
    case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES:
        return BOOT_MEMORY_KERNEL_AND_MODULES;
    case LIMINE_MEMMAP_FRAMEBUFFER:
        return BOOT_MEMORY_FRAMEBUFFER;
    case LIMINE_MEMMAP_RESERVED_MAPPED:
        return BOOT_MEMORY_RESERVED_MAPPED;
    default:
        return BOOT_MEMORY_RESERVED;
    }
}

static int copyMemoryMap(const struct limine_memmap_response *memoryMap, struct BootInfo *info) {
    if (memoryMap->entry_count > BOOT_MAX_MEMORY_REGIONS) {
        return bootRefuse(info, -E2BIG, "more memory map entries than the kernel keeps");
    }
    for (uint64_t index = 0; index < memoryMap->entry_count; index++) {
        const struct limine_memmap_entry *entry = memoryMap->entries[index];
        info->memoryRegions[index] = (struct BootMemoryRegion){
            .base = entry->base,
            .length = entry->length,
            .type = memoryType(entry->type),
        };
    }
    info->memoryRegionCount = memoryMap->entry_count;
    return 0;
}

// The turn a panel needs, a field of response revision 2 on. A value the protocol does not name is taken as none: the
// picture may show turned, but it shows.
static enum BootRotation rotation(const struct limine_framebuffer_response *framebuffers,
                                  const struct limine_framebuffer *framebuffer) {
    if (framebuffers->revision < 2) {
        return BOOT_ROTATION_0;
    }
    switch (framebuffer->upright_rotation) {
    case LIMINE_FRAMEBUFFER_ROTATE_90:
        return BOOT_ROTATION_90;
    case LIMINE_FRAMEBUFFER_ROTATE_180:
        return BOOT_ROTATION_180;
    case LIMINE_FRAMEBUFFER_ROTATE_270:
        return BOOT_ROTATION_270;
    default:
        return BOOT_ROTATION_0;
    }
}

// The first framebuffer, the one the firmware set up: the screen Limine itself drew on.
static void copyFramebuffer(const struct limine_framebuffer_response *framebuffers, struct BootInfo *info) {
    info->hasFramebuffer = framebuffers != nullptr && framebuffers->framebuffer_count > 0;
    if (!info->hasFramebuffer) {
        info->screenRefusal = "the loader gave none";
        return;
    }
    const struct limine_framebuffer *framebuffer = framebuffers->framebuffers[0];
    info->framebuffer = (struct BootFramebuffer){
        .address = framebuffer->address,
        .width = framebuffer->width,
        .height = framebuffer->height,
        .pitch = framebuffer->pitch,
        .bitsPerPixel = framebuffer->bpp,
        .pixels = framebuffer->memory_model == LIMINE_FRAMEBUFFER_RGB ? BOOT_PIXELS_RGB : BOOT_PIXELS_OTHER,
        .redSize = framebuffer->red_mask_size,
        .redShift = framebuffer->red_mask_shift,
        .greenSize = framebuffer->green_mask_size,
        .greenShift = framebuffer->green_mask_shift,
        .blueSize = framebuffer->blue_mask_size,
        .blueShift = framebuffer->blue_mask_shift,
        .rotation = rotation(framebuffers, framebuffer),
    };
}

// A line past the roof is cut there, as Linux's setup_arch cuts it (strscpy), and noted.
static void copyCommandLine(const struct limine_executable_cmdline_response *commandLine, struct BootInfo *info) {
    const char *line = commandLine == nullptr ? "" : commandLine->cmdline;
    size_t length = 0;
    while (line[length] != '\0' && length < COMMAND_LINE_SIZE - 1) {
        info->commandLine[length] = line[length];
        length++;
    }
    info->commandLine[length] = '\0';
    info->commandLineCut = line[length] != '\0';
}

// The kernel's symbols copied out of its file, which lies in the loader's memory; a file missing or unreadable means
// no names, not a stop.
static void copySymbols(const struct limine_executable_file_response *response, struct BootInfo *info) {
    symbolsInit(&info->symbols, info->symbolRoom, BOOT_MAX_SYMBOLS, info->symbolNames, BOOT_SYMBOL_NAMES_SIZE);
    info->symbolsRefusal = nullptr;
    if (response == nullptr || response->executable_file == nullptr) {
        info->symbolsRefusal = "Limine gave no kernel file";
        return;
    }
    const struct limine_file *file = response->executable_file;
    if (elfReadSymbols(file->address, file->size, &info->symbols) != 0) {
        info->symbolsRefusal = "the kernel file is not an ELF whose symbols the kernel can read";
    }
}

// The RSDP lies in Limine's direct map from base revision 4 on; anything below the map is not an address it gives.
static uint64_t rsdpPhysical(const struct limine_rsdp_response *rsdp, uint64_t directMapOffset) {
    uint64_t address = rsdp != nullptr ? (uint64_t)(uintptr_t)rsdp->address : 0;
    return address >= directMapOffset ? address - directMapOffset : 0;
}

// The other cores, parked by Limine in its own memory: only the count and where the boot core is are kept; a list
// that is empty or lacks the boot core leaves the boot core alone.
static void copyCores(const struct limine_mp_response *mp, struct BootInfo *info) {
    info->coreCount = 1;
    info->coresX2apic = false;
    info->loaderCores = nullptr;
    info->loaderBootIndex = 0;
    if (mp == nullptr) {
        info->coresRefusal = "Limine gave no MP answer";
        return;
    }
    if (mp->cpus == nullptr || mp->cpu_count == 0) {
        info->coresRefusal = "Limine's list of cores is empty";
        return;
    }
    size_t bootIndex = 0;
    while (bootIndex < mp->cpu_count && mp->cpus[bootIndex]->lapic_id != mp->bsp_lapic_id) {
        bootIndex++;
    }
    if (bootIndex == mp->cpu_count) {
        info->coresRefusal = "the boot core is not on Limine's list of cores";
        return;
    }
    info->coresRefusal = nullptr;
    info->coreCount = mp->cpu_count;
    info->coresX2apic = (mp->flags & LIMINE_MP_RESPONSE_X86_64_X2APIC) != 0;
    info->loaderCores = mp->cpus;
    info->loaderBootIndex = bootIndex;
}

// Our number index to Limine's: the boot core taken out of its place and put first.
static const struct limine_mp_info *loaderCore(const struct BootInfo *info, size_t index) {
    struct limine_mp_info *const *cores = info->loaderCores;
    if (index == 0) {
        return cores[info->loaderBootIndex];
    }
    return cores[index <= info->loaderBootIndex ? index - 1 : index];
}

bool bootCoreAt(const struct BootInfo *info, size_t index, struct BootCore *core) {
    if (info->loaderCores == nullptr || index >= info->coreCount) {
        return false;
    }
    const struct limine_mp_info *loader = loaderCore(info, index);
    *core = (struct BootCore){.apicId = loader->lapic_id, .acpiId = loader->processor_id};
    return true;
}

// The kernel's entry for released cores, written before any core is released, so each reads it after its acquire.
static void (*releasedEntry)(uint64_t argument);

// Where Limine jumps, with the core's own entry: the kernel's argument handed on.
static void enterFromLimine(struct limine_mp_info *core) {
    releasedEntry(core->extra_argument);
}

int bootReleaseCore(const struct BootInfo *info, size_t index, void (*entry)(uint64_t argument), uint64_t argument) {
    if (info->loaderCores == nullptr || index == 0 || index >= info->coreCount) {
        return -EINVAL;
    }
    struct limine_mp_info *core = (struct limine_mp_info *)loaderCore(info, index);
    releasedEntry = entry;
    core->extra_argument = argument;
    // Limine's protocol: the argument is visible before the address, which the parked core reads with acquire.
    __atomic_store_n(&core->goto_address, enterFromLimine, __ATOMIC_RELEASE);
    return 0;
}

int limineCopy(const struct LimineAnswers *answers, struct BootInfo *info) {
    info->refusal = nullptr;
    info->screenRefusal = nullptr;
    if (!answers->revisionSupported) {
        return bootRefuse(info, -EOPNOTSUPP, "Limine does not speak the protocol revision the kernel asks for");
    }
    if (answers->memoryMap == nullptr) {
        return bootRefuse(info, -ENODATA, "Limine gave no memory map");
    }
    if (answers->directMap == nullptr) {
        return bootRefuse(info, -ENODATA, "Limine gave no direct map");
    }
    if (answers->kernelAddress == nullptr) {
        return bootRefuse(info, -ENODATA, "Limine gave no kernel address");
    }
    int error = copyMemoryMap(answers->memoryMap, info);
    if (error != 0) {
        return error;
    }
    copyCommandLine(answers->commandLine, info);
    info->directMapOffset = answers->directMap->offset;
    info->kernelPhysicalBase = answers->kernelAddress->physical_base;
    info->kernelVirtualBase = answers->kernelAddress->virtual_base;
    info->rsdpPhysical = rsdpPhysical(answers->rsdp, info->directMapOffset);
    copyFramebuffer(answers->framebuffers, info);
    copySymbols(answers->executableFile, info);
    copyCores(answers->mp, info);
    // Checked here, so no caller gets an unchecked hand-over.
    return bootCheck(info);
}
