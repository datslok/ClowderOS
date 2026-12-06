#include "boot/limine_copy.h"
#include "elf_helpers.h"
#include "lib/errno.h"
#include "test.h"

#include <string.h>

// A made-up hand-over, as Limine would leave it: answers pointing at responses, responses at their entries.
static struct {
    struct limine_memmap_entry entries[BOOT_MAX_MEMORY_REGIONS + 1];
    struct limine_memmap_entry *entryPointers[BOOT_MAX_MEMORY_REGIONS + 1];
    struct limine_memmap_response memoryMap;
    struct limine_hhdm_response directMap;
    struct limine_executable_address_response kernelAddress;
    struct limine_framebuffer framebuffer;
    struct limine_framebuffer *framebufferPointer;
    struct limine_framebuffer_response framebuffers;
    char commandLineText[COMMAND_LINE_SIZE + 1];
    struct limine_executable_cmdline_response commandLine;
    struct limine_file kernelFile;
    struct limine_executable_file_response executableFile;
    struct limine_rsdp_response rsdp;
    struct limine_file moduleFiles[BOOT_MAX_MODULES + 1];
    struct limine_file *modulePointers[BOOT_MAX_MODULES + 1];
    struct limine_module_response modules;
    struct LimineAnswers answers;
} fake;

static struct BootInfo info;

// A QEMU-like hand-over with three memory map entries, a 1280x800 screen and a command line. Its colours sit at bits
// 24, 16 and 8 (a layout firmware uses too), so no field of the copy is 0 by chance.
static struct LimineAnswers *fakeHandOver(void) {
    fake.entries[0] = (struct limine_memmap_entry){.base = 0x1000, .length = 0x9f000, .type = LIMINE_MEMMAP_USABLE};
    fake.entries[1] = (struct limine_memmap_entry){.base = 0xa0000, .length = 0x60000, .type = LIMINE_MEMMAP_RESERVED};
    fake.entries[2] =
        (struct limine_memmap_entry){.base = 0x200000, .length = 0x5000, .type = LIMINE_MEMMAP_EXECUTABLE_AND_MODULES};
    for (size_t index = 0; index <= BOOT_MAX_MEMORY_REGIONS; index++) {
        fake.entryPointers[index] = &fake.entries[index];
    }
    fake.memoryMap = (struct limine_memmap_response){.entry_count = 3, .entries = fake.entryPointers};
    fake.directMap = (struct limine_hhdm_response){.offset = 0xffff800000000000};
    fake.kernelAddress =
        (struct limine_executable_address_response){.physical_base = 0x200000, .virtual_base = 0xffffffff80000000};
    fake.framebuffer = (struct limine_framebuffer){
        .address = (void *)0xffff8000fd000000,
        .width = 1280,
        .height = 800,
        .pitch = 5120,
        .bpp = 32,
        .memory_model = LIMINE_FRAMEBUFFER_RGB,
        .red_mask_size = 8,
        .red_mask_shift = 24,
        .green_mask_size = 8,
        .green_mask_shift = 16,
        .blue_mask_size = 8,
        .blue_mask_shift = 8,
    };
    fake.framebufferPointer = &fake.framebuffer;
    fake.framebuffers =
        (struct limine_framebuffer_response){.framebuffer_count = 1, .framebuffers = &fake.framebufferPointer};
    for (size_t index = 0; index < sizeof fake.commandLineText; index++) {
        fake.commandLineText[index] = '\0';
    }
    const char line[] = "quiet test-exit";
    for (size_t index = 0; index < sizeof line; index++) {
        fake.commandLineText[index] = line[index];
    }
    fake.commandLine = (struct limine_executable_cmdline_response){.cmdline = fake.commandLineText};
    elfFakeMake();
    fake.kernelFile = (struct limine_file){.address = elfFake, .size = ELF_FAKE_SIZE};
    fake.executableFile = (struct limine_executable_file_response){.executable_file = &fake.kernelFile};
    // In Limine's direct map, as base revision 4 on gives it.
    fake.rsdp = (struct limine_rsdp_response){.address = (void *)0xffff80007ffe0014};
    // Two programs after the kernel, in its region, through Limine's direct map.
    for (size_t index = 0; index <= BOOT_MAX_MODULES; index++) {
        fake.moduleFiles[index] =
            (struct limine_file){.address = (void *)0xffff800000204000, .size = 0x100, .string = ""};
        fake.modulePointers[index] = &fake.moduleFiles[index];
    }
    fake.moduleFiles[0] = (struct limine_file){.address = (void *)0xffff800000203000, .size = 0x1000, .string = "init"};
    fake.moduleFiles[1] = (struct limine_file){.address = (void *)0xffff800000204000, .size = 0x800, .string = "pie"};
    fake.modules = (struct limine_module_response){.module_count = 2, .modules = fake.modulePointers};
    fake.answers = (struct LimineAnswers){
        .revisionSupported = true,
        .memoryMap = &fake.memoryMap,
        .directMap = &fake.directMap,
        .kernelAddress = &fake.kernelAddress,
        .framebuffers = &fake.framebuffers,
        .commandLine = &fake.commandLine,
        .executableFile = &fake.executableFile,
        .rsdp = &fake.rsdp,
        .modules = &fake.modules,
        .kernelRunsAt = 0xffffffff80000000,
    };
    return &fake.answers;
}

// Modules (Limine's module_path lines): kept as physical addresses, as the kernel reaches memory through its own
// direct map, with the strings that name them.
TEST(theModulesAreKeptWithTheirNames) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    REQUIRE_EQUAL(info.moduleCount, 2u);
    CHECK_EQUAL(info.modules[0].physical, 0x203000u);
    CHECK_EQUAL(info.modules[0].size, 0x1000u);
    CHECK_EQUAL(info.modules[0].name, "init");
    CHECK_EQUAL(info.modules[1].physical, 0x204000u);
    CHECK_EQUAL(info.modules[1].size, 0x800u);
    CHECK_EQUAL(info.modules[1].name, "pie");
    CHECK_EQUAL(info.moduleRefusal, (const char *)nullptr);
    CHECK(bootModuleFind(&info, "pie") == &info.modules[1]);
    CHECK(bootModuleFind(&info, "pi") == nullptr);
    CHECK(bootModuleFind(&info, "pie2") == nullptr);
}

TEST(withoutModulesThereAreNone) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->modules = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.moduleCount, 0u);
    CHECK(bootModuleFind(&info, "init") == nullptr);
}

// A module the kernel might hand out as free memory, or reach outside memory, is dropped, as Linux drops an initrd
// overlapping memory in use; the others are kept, in order.
TEST(aModuleOutsideTheKernelsMemoryIsDropped) {
    const struct limine_file bad[] = {
        {.address = (void *)0xffff800000204800, .size = 0x1000, .string = "past"},
        {.address = (void *)0xffff800000001000, .size = 0x100, .string = "usable"},
        {.address = (void *)0x204000, .size = 0x100, .string = "below the direct map"},
        {.address = (void *)0xffff800000204000, .size = UINT64_MAX, .string = "wrapping"},
        {.address = nullptr, .size = 0x100, .string = "no address"},
    };
    for (size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
        fakeHandOver();
        fake.moduleFiles[1] = fake.moduleFiles[0];
        fake.moduleFiles[0] = bad[index];
        REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
        REQUIRE_EQUAL(info.moduleCount, 1u);
        CHECK_EQUAL(info.modules[0].name, "init");
        CHECK_EQUAL(info.moduleRefusal, "a module outside the kernel's and modules' memory");
    }
}

TEST(modulesPastTheRoofAreDropped) {
    fakeHandOver();
    fake.modules.module_count = BOOT_MAX_MODULES + 1;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.moduleCount, BOOT_MAX_MODULES);
    CHECK_EQUAL(info.moduleRefusal, "more modules than the kernel keeps");
}

// A name past the roof is cut, as the command line is; a missing one is empty.
TEST(aModulesLongNameIsCut) {
    fakeHandOver();
    static char name[BOOT_MODULE_NAME_SIZE + 10];
    memset(name, 'n', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    fake.moduleFiles[0].string = name;
    fake.moduleFiles[1].string = nullptr;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    REQUIRE_EQUAL(info.moduleCount, 2u);
    name[BOOT_MODULE_NAME_SIZE - 1] = '\0';
    CHECK_EQUAL(info.modules[0].name, (const char *)name);
    CHECK_EQUAL(info.modules[1].name, "");
}

// Limine's KASLR moved the kernel: its file's symbols, at link addresses, move by the same slide, so a call stack's
// addresses find their names.
TEST(theKernelsSymbolsMoveWithIt) {
    struct LimineAnswers *answers = fakeHandOver();
    fake.kernelAddress.virtual_base = 0xffffffff80000000 + 0x123000;
    answers->kernelRunsAt = fake.kernelAddress.virtual_base;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.kernelSlide, (uint64_t)0x123000);
    const struct Symbol *main = symbolsFind(&info.symbols, 0xffffffff80124000);
    REQUIRE(main != nullptr);
    CHECK_EQUAL(symbolsName(&info.symbols, main), "main");
    CHECK(symbolsFind(&info.symbols, 0xffffffff80001000) == nullptr);
}

// The kernel maps itself from the address Limine gives, so one that is not where its code runs is refused.
TEST(aKernelAddressNotWhereItRunsIsRefused) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->kernelRunsAt = 0xffffffff80000000 + 0x123000;
    CHECK_EQUAL(limineCopy(answers, &info), -EFAULT);
    CHECK_EQUAL(info.refusal, "Limine's kernel address is not where the kernel runs");
}

// ACPI's tables lie outside our direct map, so the kernel keeps the RSDP's physical address and maps it itself.
TEST(theRsdpIsKeptAsAPhysicalAddress) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    CHECK_EQUAL(info.rsdpPhysical, 0x7ffe0014u);
}

// No ACPI is no stop: the kernel then says so and runs on one core, as Linux.
TEST(withoutAnRsdpItIsZero) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->rsdp = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.rsdpPhysical, 0u);
    fakeHandOver();
    fake.rsdp.address = nullptr;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.rsdpPhysical, 0u);
}

// An address below the direct map is not one Limine's revision gives: taken as none rather than as a wild address.
TEST(anRsdpOutsideTheDirectMapIsNone) {
    fakeHandOver();
    fake.rsdp.address = (void *)0x7ffe0014;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.rsdpPhysical, 0u);
}

// A command line of this many letters.
static void fakeCommandLineOfLength(size_t length) {
    for (size_t index = 0; index < length; index++) {
        fake.commandLineText[index] = 'x';
    }
    fake.commandLineText[length] = '\0';
}

TEST(theHandOverIsCopied) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    REQUIRE_EQUAL(info.memoryRegionCount, 3u);
    CHECK_EQUAL(info.memoryRegions[0].base, 0x1000u);
    CHECK_EQUAL(info.memoryRegions[0].length, 0x9f000u);
    CHECK_EQUAL(info.memoryRegions[0].type, BOOT_MEMORY_USABLE);
    CHECK_EQUAL(info.memoryRegions[2].base, 0x200000u);
    CHECK_EQUAL(info.memoryRegions[2].type, BOOT_MEMORY_KERNEL_AND_MODULES);
    CHECK_EQUAL(info.directMapOffset, 0xffff800000000000u);
    CHECK_EQUAL(info.kernelPhysicalBase, 0x200000u);
    CHECK_EQUAL(info.kernelVirtualBase, 0xffffffff80000000u);
    REQUIRE_EQUAL(info.hasFramebuffer, true);
    CHECK_EQUAL(info.framebuffer.address, (void *)0xffff8000fd000000);
    CHECK_EQUAL(info.framebuffer.width, 1280u);
    CHECK_EQUAL(info.framebuffer.height, 800u);
    CHECK_EQUAL(info.framebuffer.pitch, 5120u);
    CHECK_EQUAL(info.framebuffer.bitsPerPixel, 32u);
    CHECK_EQUAL(info.framebuffer.pixels, BOOT_PIXELS_RGB);
    CHECK_EQUAL(info.framebuffer.redSize, 8u);
    CHECK_EQUAL(info.framebuffer.redShift, 24u);
    CHECK_EQUAL(info.framebuffer.greenSize, 8u);
    CHECK_EQUAL(info.framebuffer.greenShift, 16u);
    CHECK_EQUAL(info.framebuffer.blueSize, 8u);
    CHECK_EQUAL(info.framebuffer.blueShift, 8u);
    CHECK_EQUAL(info.commandLine, "quiet test-exit");
}

// The turn a panel needs to look upright: from response revision 2 on, as the field exists only there; a value the
// protocol does not name is taken as none, so the screen still shows, perhaps turned.
TEST(theScreensRotationIsCopied) {
    struct LimineAnswers *answers = fakeHandOver();
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.framebuffer.rotation, BOOT_ROTATION_0);
    const uint64_t limineTurns[] = {LIMINE_FRAMEBUFFER_ROTATE_0,
                                    LIMINE_FRAMEBUFFER_ROTATE_90,
                                    LIMINE_FRAMEBUFFER_ROTATE_180,
                                    LIMINE_FRAMEBUFFER_ROTATE_270,
                                    4,
                                    UINT64_MAX};
    const enum BootRotation ours[] = {BOOT_ROTATION_0,   BOOT_ROTATION_90, BOOT_ROTATION_180,
                                      BOOT_ROTATION_270, BOOT_ROTATION_0,  BOOT_ROTATION_0};
    for (size_t index = 0; index < sizeof ours / sizeof ours[0]; index++) {
        answers = fakeHandOver();
        fake.framebuffers.revision = 2;
        fake.framebuffer.upright_rotation = limineTurns[index];
        REQUIRE_EQUAL(limineCopy(answers, &info), 0);
        CHECK_EQUAL(info.framebuffer.rotation, ours[index]);
    }
    answers = fakeHandOver();
    fake.framebuffers.revision = 1;
    fake.framebuffer.upright_rotation = LIMINE_FRAMEBUFFER_ROTATE_90;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.framebuffer.rotation, BOOT_ROTATION_0);
}

// Limine's answers live in memory the kernel reuses later: the copy must not point into them.
TEST(theCopyOutlivesLiminesMemory) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    fake.entries[0].base = 0xdead000;
    fake.commandLineText[0] = 'Q';
    CHECK_EQUAL(info.memoryRegions[0].base, 0x1000u);
    CHECK_EQUAL(info.commandLine, "quiet test-exit");
}

// Each of Limine's memory types has one of ours; a type it adds later is kept away from, as Linux, FreeBSD and
// Managarm treat unknown types (docs/research/BOOT.md).
TEST(eachMemoryTypeHasOurs) {
    const uint64_t limineTypes[] = {
        LIMINE_MEMMAP_USABLE,
        LIMINE_MEMMAP_RESERVED,
        LIMINE_MEMMAP_ACPI_RECLAIMABLE,
        LIMINE_MEMMAP_ACPI_NVS,
        LIMINE_MEMMAP_BAD_MEMORY,
        LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE,
        LIMINE_MEMMAP_EXECUTABLE_AND_MODULES,
        LIMINE_MEMMAP_FRAMEBUFFER,
        LIMINE_MEMMAP_RESERVED_MAPPED,
        99,
    };
    const enum BootMemoryType ours[] = {
        BOOT_MEMORY_USABLE,
        BOOT_MEMORY_RESERVED,
        BOOT_MEMORY_ACPI_RECLAIMABLE,
        BOOT_MEMORY_ACPI_NVS,
        BOOT_MEMORY_BAD,
        BOOT_MEMORY_LOADER_RECLAIMABLE,
        BOOT_MEMORY_KERNEL_AND_MODULES,
        BOOT_MEMORY_FRAMEBUFFER,
        BOOT_MEMORY_RESERVED_MAPPED,
        BOOT_MEMORY_RESERVED,
    };
    struct LimineAnswers *answers = fakeHandOver();
    constexpr size_t count = sizeof limineTypes / sizeof limineTypes[0];
    for (size_t index = 0; index < count; index++) {
        fake.entries[index] =
            (struct limine_memmap_entry){.base = index * 0x1000, .length = 0x1000, .type = limineTypes[index]};
    }
    fake.memoryMap.entry_count = count;
    // The kernel in its region, the seventh entry, so the hand-over passes the checks.
    fake.kernelAddress.physical_base = 6 * 0x1000;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    for (size_t index = 0; index < count; index++) {
        CHECK_EQUAL(info.memoryRegions[index].type, ours[index]);
    }
}

TEST(anUnsupportedRevisionStops) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->revisionSupported = false;
    CHECK_EQUAL(limineCopy(answers, &info), -EOPNOTSUPP);
    CHECK_EQUAL(info.refusal, "Limine does not speak the protocol revision the kernel asks for");
}

// Limine leaves a response null when it cannot answer; the kernel cannot run without these three.
TEST(aMissingAnswerStops) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->memoryMap = nullptr;
    CHECK_EQUAL(limineCopy(answers, &info), -ENODATA);
    CHECK_EQUAL(info.refusal, "Limine gave no memory map");
    answers = fakeHandOver();
    answers->directMap = nullptr;
    CHECK_EQUAL(limineCopy(answers, &info), -ENODATA);
    CHECK_EQUAL(info.refusal, "Limine gave no direct map");
    answers = fakeHandOver();
    answers->kernelAddress = nullptr;
    CHECK_EQUAL(limineCopy(answers, &info), -ENODATA);
    CHECK_EQUAL(info.refusal, "Limine gave no kernel address");
}

TEST(theMemoryMapHasARoof) {
    struct LimineAnswers *answers = fakeHandOver();
    // A page each, one after another, the kernel's among them, so the hand-over passes the checks.
    for (size_t index = 0; index <= BOOT_MAX_MEMORY_REGIONS; index++) {
        fake.entries[index] =
            (struct limine_memmap_entry){.base = index * 0x1000, .length = 0x1000, .type = LIMINE_MEMMAP_USABLE};
    }
    fake.entries[0x100].type = LIMINE_MEMMAP_EXECUTABLE_AND_MODULES;
    fake.kernelAddress.physical_base = 0x100000;
    fake.memoryMap.entry_count = BOOT_MAX_MEMORY_REGIONS;
    CHECK_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.memoryRegionCount, BOOT_MAX_MEMORY_REGIONS);
    fake.memoryMap.entry_count = BOOT_MAX_MEMORY_REGIONS + 1;
    CHECK_EQUAL(limineCopy(answers, &info), -E2BIG);
    CHECK_EQUAL(info.refusal, "more memory map entries than the kernel keeps");
}

// No screen is no reason to stop: the kernel runs on, as Managarm does.
TEST(noFramebufferMeansNoScreen) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->framebuffers = nullptr;
    CHECK_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.hasFramebuffer, false);
    CHECK_EQUAL(info.screenRefusal, "the loader gave none");
    answers = fakeHandOver();
    fake.framebuffers.framebuffer_count = 0;
    CHECK_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.hasFramebuffer, false);
    CHECK_EQUAL(info.screenRefusal, "the loader gave none");
}

TEST(aMissingCommandLineIsEmpty) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->commandLine = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.commandLine, "");
}

// Linux's limit on x86 (COMMAND_LINE_SIZE, its end byte included). A longer line is cut there, as Linux's strscpy
// cuts it in setup_arch; unlike Linux, which says nothing, the cut is noted so the kernel can warn.
TEST(aCommandLinePastLinuxsSizeIsCut) {
    struct LimineAnswers *answers = fakeHandOver();
    fakeCommandLineOfLength(COMMAND_LINE_SIZE - 1);
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.commandLine[COMMAND_LINE_SIZE - 2], 'x');
    CHECK_EQUAL(info.commandLine[COMMAND_LINE_SIZE - 1], '\0');
    CHECK_EQUAL(info.commandLineCut, false);
    fakeCommandLineOfLength(COMMAND_LINE_SIZE);
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.commandLine[COMMAND_LINE_SIZE - 2], 'x');
    CHECK_EQUAL(info.commandLine[COMMAND_LINE_SIZE - 1], '\0');
    CHECK_EQUAL(info.commandLineCut, true);
}

// The copy ends with the checks (tests/boot_check_test.c), so no caller gets an unchecked hand-over.
TEST(theCopyIsChecked) {
    struct LimineAnswers *answers = fakeHandOver();
    fake.entries[0].base = 0x1800;
    CHECK_EQUAL(limineCopy(answers, &info), -EINVAL);
    CHECK_EQUAL(info.refusal, "usable memory not in whole pages");
}

// A copy that passes clears the reasons a failed one left, so a stale one is never logged.
TEST(aPassingCopyLeavesNoReason) {
    struct LimineAnswers *answers = fakeHandOver();
    fake.entries[0].base = 0x1800;
    answers->framebuffers = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), -EINVAL);
    REQUIRE(info.screenRefusal != nullptr);
    answers = fakeHandOver();
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.refusal, (const char *)nullptr);
    CHECK_EQUAL(info.screenRefusal, (const char *)nullptr);
}

// Only Limine's RGB layout has a name of ours; any other it adds later is "other", which the checks refuse.
TEST(anUnknownPixelLayoutIsOther) {
    struct LimineAnswers *answers = fakeHandOver();
    fake.framebuffer.memory_model = 2;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.framebuffer.pixels, BOOT_PIXELS_OTHER);
}

// The kernel's own ELF, as Limine hands it over, names its functions and data (lib/elf.h), copied out of the file.
TEST(theKernelsSymbolsComeFromItsFile) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->executableFile = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    CHECK(info.symbolsRefusal == nullptr);
    CHECK_EQUAL(info.symbols.count, 2u);
    elfFakeMake();
    const struct Symbol *main = symbolsFind(&info.symbols, 0xffffffff80001000);
    REQUIRE(main != nullptr);
    CHECK_EQUAL(symbolsName(&info.symbols, main), "main");
}

// No file, or one the kernel cannot read: no names, said why, and the boot goes on.
TEST(withoutAReadableKernelFileThereAreNoNames) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->executableFile = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.symbolsRefusal, "Limine gave no kernel file");
    CHECK_EQUAL(info.symbols.count, 0u);
    fakeHandOver();
    fake.executableFile.executable_file = nullptr;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.symbolsRefusal, "Limine gave no kernel file");
    fakeHandOver();
    elfFake[0] = 0;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.symbolsRefusal, "the kernel file is not an ELF whose symbols the kernel can read");
    CHECK_EQUAL(info.symbols.count, 0u);
}
