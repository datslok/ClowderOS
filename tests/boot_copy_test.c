#include "boot/limine_copy.h"
#include "elf_helpers.h"
#include "lib/errno.h"
#include "test.h"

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
    struct limine_mp_info cores[4];
    struct limine_mp_info *corePointers[4];
    struct limine_mp_response mp;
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
    // Four cores with APIC IDs 0, 2, 4, 6 and ACPI IDs 10-13; the boot core (APIC ID 2) second in Limine's list.
    for (uint32_t index = 0; index < 4; index++) {
        fake.cores[index] = (struct limine_mp_info){.processor_id = 10 + index, .lapic_id = index * 2};
        fake.corePointers[index] = &fake.cores[index];
    }
    fake.mp = (struct limine_mp_response){
        .flags = LIMINE_MP_RESPONSE_X86_64_X2APIC, .bsp_lapic_id = 2, .cpu_count = 4, .cpus = fake.corePointers};
    fake.answers = (struct LimineAnswers){
        .revisionSupported = true,
        .memoryMap = &fake.memoryMap,
        .directMap = &fake.directMap,
        .kernelAddress = &fake.kernelAddress,
        .framebuffers = &fake.framebuffers,
        .commandLine = &fake.commandLine,
        .executableFile = &fake.executableFile,
        .rsdp = &fake.rsdp,
        .mp = &fake.mp,
    };
    return &fake.answers;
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

// Our core numbers: the boot core is 0, the others follow in Limine's order, as Linux numbers the boot CPU 0.
TEST(theCoresAreCopiedTheBootCoreFirst) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    REQUIRE_EQUAL(info.coreCount, 4u);
    CHECK(info.coresX2apic);
    CHECK(info.coresRefusal == nullptr);
    const uint32_t apicIds[] = {2, 0, 4, 6};
    const uint32_t acpiIds[] = {11, 10, 12, 13};
    for (size_t index = 0; index < 4; index++) {
        struct BootCore core = {};
        REQUIRE(bootCoreAt(&info, index, &core));
        CHECK_EQUAL(core.apicId, apicIds[index]);
        CHECK_EQUAL(core.acpiId, acpiIds[index]);
    }
    struct BootCore past = {};
    CHECK(!bootCoreAt(&info, 4, &past));
}

// Without the MP answer no other core was started: the boot core alone, which no list describes.
TEST(withoutAnMpAnswerTheBootCoreIsAlone) {
    struct LimineAnswers *answers = fakeHandOver();
    answers->mp = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(info.coreCount, 1u);
    CHECK(!info.coresX2apic);
    CHECK_EQUAL(info.coresRefusal, "Limine gave no MP answer");
    struct BootCore core = {};
    CHECK(!bootCoreAt(&info, 0, &core));
}

// A list without the boot core, or an empty one, is not trusted: no other core is used, and the boot goes on.
TEST(aBrokenCoreListLeavesTheBootCoreAlone) {
    fakeHandOver();
    fake.mp.bsp_lapic_id = 7;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.coreCount, 1u);
    CHECK_EQUAL(info.coresRefusal, "the boot core is not on Limine's list of cores");
    fakeHandOver();
    fake.mp.cpus = nullptr;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.coreCount, 1u);
    CHECK_EQUAL(info.coresRefusal, "Limine's list of cores is empty");
    fakeHandOver();
    fake.mp.cpu_count = 0;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    CHECK_EQUAL(info.coreCount, 1u);
    CHECK_EQUAL(info.coresRefusal, "Limine's list of cores is empty");
}

// What the parked core does when its goto_address is written: calls it with its own entry, as Limine's parking loop.
static uint64_t enteredWith;
static unsigned enteredCount;

static void fakeEntry(uint64_t argument) {
    enteredWith = argument;
    enteredCount++;
}

// The protocol: extra_argument first, then goto_address by a release store; the core passes its entry to the
// kernel's function, which gets the argument.
TEST(aReleasedCoreRunsTheEntryWithItsArgument) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    enteredCount = 0;
    CHECK_EQUAL(bootReleaseCore(&info, 2, fakeEntry, 0x1234), 0);
    // Our core 2 is Limine's third entry (APIC ID 4): the boot core is Limine's second.
    CHECK_EQUAL(fake.cores[2].extra_argument, 0x1234u);
    REQUIRE(fake.cores[2].goto_address != nullptr);
    CHECK(fake.cores[0].goto_address == nullptr);
    CHECK(fake.cores[3].goto_address == nullptr);
    fake.cores[2].goto_address(&fake.cores[2]);
    CHECK_EQUAL(enteredCount, 1u);
    CHECK_EQUAL(enteredWith, 0x1234u);
}

// The boot core is running already; a number past the list or without one names no core.
TEST(onlyAnotherListedCoreIsReleased) {
    REQUIRE_EQUAL(limineCopy(fakeHandOver(), &info), 0);
    CHECK_EQUAL(bootReleaseCore(&info, 0, fakeEntry, 1), -EINVAL);
    CHECK(fake.cores[1].goto_address == nullptr);
    CHECK_EQUAL(bootReleaseCore(&info, 4, fakeEntry, 1), -EINVAL);
    struct LimineAnswers *answers = fakeHandOver();
    answers->mp = nullptr;
    REQUIRE_EQUAL(limineCopy(answers, &info), 0);
    CHECK_EQUAL(bootReleaseCore(&info, 1, fakeEntry, 1), -EINVAL);
}

// The boot core first in Limine's list, as Limine puts it today, and last.
TEST(theBootCoreIsFoundAnywhereInTheList) {
    fakeHandOver();
    fake.mp.bsp_lapic_id = 0;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    struct BootCore core = {};
    REQUIRE(bootCoreAt(&info, 0, &core));
    CHECK_EQUAL(core.apicId, 0u);
    REQUIRE(bootCoreAt(&info, 1, &core));
    CHECK_EQUAL(core.apicId, 2u);
    fake.mp.bsp_lapic_id = 6;
    REQUIRE_EQUAL(limineCopy(&fake.answers, &info), 0);
    REQUIRE(bootCoreAt(&info, 0, &core));
    CHECK_EQUAL(core.apicId, 6u);
    REQUIRE(bootCoreAt(&info, 3, &core));
    CHECK_EQUAL(core.apicId, 4u);
}
