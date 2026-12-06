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

// The most modules kept (Limine's module_path lines): the boot tests' programs now, an initramfs later.
static constexpr size_t BOOT_MAX_MODULES = 16;
static constexpr size_t BOOT_MODULE_NAME_SIZE = 64;

// A file the loader put in memory beside the kernel, in memory never handed out (BOOT_MEMORY_KERNEL_AND_MODULES),
// read through the kernel's direct map. name is the loader's string for it, cut to fit.
struct BootModule {
    uint64_t physical;
    uint64_t size;
    char name[BOOT_MODULE_NAME_SIZE];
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

// The hand-over, copied out of the loader's memory, which the kernel reuses later.
struct BootInfo {
    size_t memoryRegionCount;
    struct BootMemoryRegion memoryRegions[BOOT_MAX_MEMORY_REGIONS];
    // Where all of physical memory is mapped: physical address p is at virtual directMapOffset + p.
    uint64_t directMapOffset;
    uint64_t kernelPhysicalBase;
    uint64_t kernelVirtualBase;
    // How far the loader moved the kernel from its link address, KERNEL_VIRTUAL_BASE (docs/research/KASLR.md).
    uint64_t kernelSlide;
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
    size_t moduleCount;
    struct BootModule modules[BOOT_MAX_MODULES];
    // Why, in plain words for the log: the hand-over was refused (bootReadHandOver failed), the loader's screen
    // was dropped (hasFramebuffer false), the kernel's symbols are missing, or a module was dropped (the last
    // reason). nullptr otherwise.
    const char *refusal;
    const char *screenRefusal;
    const char *symbolsRefusal;
    const char *moduleRefusal;
};

// The module named name, or nullptr.
const struct BootModule *bootModuleFind(const struct BootInfo *info, const char *name);

// Copies the hand-over into info: 0, or a negative Linux error code when the kernel cannot run on it, with
// info->refusal saying why.
int bootReadHandOver(struct BootInfo *info);
