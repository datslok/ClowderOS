// What the boot loader hands the kernel, behind our own interface so the loader can be swapped (docs/LAYOUT.md).
#pragma once

#include "lib/command_line.h"
#include "lib/symbols.h"

#include <stddef.h>
#include <stdint.h>

// The most memory map entries kept: a UEFI PC has 100-200; Asterinas allows 512 (docs/research/BOOT.md).
static constexpr size_t BOOT_MAX_MEMORY_REGIONS = 512;

// Room for the kernel's own symbols until phase 2's allocator (docs/research/LOGGING.md): 2,048 of them, 48 KiB,
// and 32 KiB of names; the kernel has about 120.
static constexpr size_t BOOT_MAX_SYMBOLS = 2048;
static constexpr size_t BOOT_SYMBOL_NAMES_SIZE = 32 * 1024;

enum BootMemoryType : uint8_t {
    BOOT_MEMORY_USABLE,
    BOOT_MEMORY_RESERVED,
    BOOT_MEMORY_ACPI_RECLAIMABLE,
    BOOT_MEMORY_ACPI_NVS,
    BOOT_MEMORY_BAD,
    // The loader's own data, the hand-over included: reusable once the kernel has copied what it needs.
    BOOT_MEMORY_LOADER_RECLAIMABLE,
    BOOT_MEMORY_KERNEL_AND_MODULES,
    BOOT_MEMORY_FRAMEBUFFER,
    // Reserved, but mapped by the loader: ACPI and SMBIOS tables, UEFI's runtime services.
    BOOT_MEMORY_RESERVED_MAPPED,
};

struct BootMemoryRegion {
    uint64_t base;
    uint64_t length;
    enum BootMemoryType type;
};

// How a pixel's colours are laid out: only RGB, each colour some bits at some shift, is drawn on.
enum BootPixels : uint8_t {
    BOOT_PIXELS_OTHER,
    BOOT_PIXELS_RGB,
};

// The clockwise turn what is drawn needs to look upright, as on a panel mounted turned in its casing.
enum BootRotation : uint8_t {
    BOOT_ROTATION_0,
    BOOT_ROTATION_90,
    BOOT_ROTATION_180,
    BOOT_ROTATION_270,
};

// A screen's pixels in memory: row y starts pitch bytes after row y - 1; each colour is size bits at shift. The
// sizes describe memory as it is laid out, whatever the rotation.
struct BootFramebuffer {
    void *address;
    uint64_t width;
    uint64_t height;
    uint64_t pitch;
    uint16_t bitsPerPixel;
    enum BootPixels pixels;
    uint8_t redSize;
    uint8_t redShift;
    uint8_t greenSize;
    uint8_t greenShift;
    uint8_t blueSize;
    uint8_t blueShift;
    enum BootRotation rotation;
};

// A core the loader started: its local APIC's ID and its ACPI processor UID, both as the MADT names it.
struct BootCore {
    uint32_t apicId;
    uint32_t acpiId;
};

// The hand-over, copied out of the loader's memory, which the kernel reuses later.
struct BootInfo {
    size_t memoryRegionCount;
    struct BootMemoryRegion memoryRegions[BOOT_MAX_MEMORY_REGIONS];
    // Where all of physical memory is mapped: physical address p is at virtual directMapOffset + p.
    uint64_t directMapOffset;
    uint64_t kernelPhysicalBase;
    uint64_t kernelVirtualBase;
    // Where ACPI's RSDP is (acpi/tables.h), 0 when the loader gave none.
    uint64_t rsdpPhysical;
    bool hasFramebuffer;
    struct BootFramebuffer framebuffer;
    char commandLine[COMMAND_LINE_SIZE];
    // The loader's line was longer and is cut, as Linux cuts it; the kernel warns, where Linux is silent.
    bool commandLineCut;
    // The kernel's own functions and data, from its ELF file (lib/elf.h), on the two arrays below; empty when
    // symbolsRefusal says why.
    struct SymbolTable symbols;
    struct Symbol symbolRoom[BOOT_MAX_SYMBOLS];
    char symbolNames[BOOT_SYMBOL_NAMES_SIZE];
    // Why, in plain words for the log: the hand-over was refused (bootReadHandOver failed), or the loader's screen
    // was dropped (hasFramebuffer false). nullptr otherwise.
    const char *refusal;
    const char *screenRefusal;
    const char *symbolsRefusal;
    // The cores the loader started, the boot core included: 1 without a usable list, when coresRefusal says why.
    // The list itself stays in the loader's memory, read through bootCoreAt until that memory is reclaimed: its size
    // has no roof but the machine's, so it is not copied. coresX2apic: the loader turned x2APIC on in every core.
    size_t coreCount;
    bool coresX2apic;
    const char *coresRefusal;
    const void *loaderCores;
    // Where the boot core is in the loader's list, so our numbers (the boot core 0) map to its in one step.
    size_t loaderBootIndex;
};

// Copies the hand-over into info: 0, or a negative Linux error code when the kernel cannot run on it, with
// info->refusal saying why.
int bootReadHandOver(struct BootInfo *info);

// Core number index (0 the boot core, the others in the loader's order): false past coreCount or without a list.
// Only until the loader's memory is reclaimed.
bool bootCoreAt(const struct BootInfo *info, size_t index, struct BootCore *core);

// Releases core index (not the boot core) from the loader: it runs entry(argument) on the loader's stack and page
// tables, with interrupts off; entry never returns. Every release names the same entry. 0, or -EINVAL for the boot
// core or a core not on the list. Only until the loader's memory is reclaimed.
int bootReleaseCore(const struct BootInfo *info, size_t index, void (*entry)(uint64_t argument), uint64_t argument);
