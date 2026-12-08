#include "acpi/fadt.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

// FADTs built by hand, the fields at their offsets in Table 5.9; bytes past the length are garbage, as firmware's
// next table would be.
static uint8_t table[512];
static size_t length;

static void put16(size_t offset, uint16_t value) {
    memcpy(table + offset, &value, sizeof value);
}

static void put32(size_t offset, uint32_t value) {
    memcpy(table + offset, &value, sizeof value);
}

static void put64(size_t offset, uint64_t value) {
    memcpy(table + offset, &value, sizeof value);
}

// A generic address structure: I/O space, its width in bits.
static void putIo(size_t offset, uint8_t bits, uint64_t address) {
    table[offset] = 1;
    table[offset + 1] = bits;
    table[offset + 2] = 0;
    table[offset + 3] = 0;
    put64(offset + 4, address);
}

static void startFadt(uint32_t size, uint8_t revision) {
    memset(table, 0xee, sizeof table);
    memset(table, 0, size);
    memcpy(table, "FACP", 4);
    put32(4, size);
    table[8] = revision;
    length = size;
}

// QEMU's q35 FADT, revision 3: the 32-bit FACS and DSDT, SCI 9, the PM timer at port 0x608 in both fields, the
// reset register at port 0xcf9.
static void qemuFadt(void) {
    startFadt(244, 3);
    put32(36, 0x7ffe0000);
    put32(40, 0x7ffe0040);
    put16(46, 9);
    put32(76, 0x608);
    table[91] = 4;
    put16(109, 0x3);
    put32(112, 0x4a5);
    putIo(116, 8, 0xcf9);
    table[128] = 0xf;
    putIo(208, 32, 0x608);
}

static struct Collected logged;
static struct LogConsole console;
static struct Fadt fadt;

// Read and logged at Linux's debug level, so the debug lines show too.
static void readFadt(void) {
    logged = (struct Collected){0};
    int level = kernelLog.consoleLevel;
    kernelLog.consoleLevel = LOG_CONSOLE_LEVEL_DEBUG;
    collectFromNow(&kernelLog, &console, &logged);
    fadtRead(&fadt, table, length);
    fadtLog(&fadt);
    logRemoveConsole(&kernelLog, &console);
    kernelLog.consoleLevel = level;
}

static bool hasLine(const char *line) {
    return strstr(logged.text, line) != nullptr;
}

// ACPICA's BIOS warning, its text in two parts, as the lines are long.
static bool hasWarning(const char *start, const char *end) {
    char line[256];
    snprintf(line, sizeof line, "ACPI BIOS Warning (bug): %s%s\n", start, end);
    return hasLine(line);
}

TEST(qemusFadtGivesItsFields) {
    qemuFadt();
    readFadt();
    CHECK_EQUAL(fadt.revision, 3u);
    CHECK_EQUAL(fadt.dsdt, 0x7ffe0040u);
    CHECK_EQUAL(fadt.facs, 0x7ffe0000u);
    CHECK_EQUAL(fadt.sciInterrupt, 9u);
    CHECK_EQUAL(fadt.bootFlags, FADT_LEGACY_DEVICES | FADT_8042);
    CHECK((fadt.flags & FADT_RESET_REGISTER) != 0);
    CHECK_EQUAL(fadt.pmTimerPort, 0x608u);
    CHECK_EQUAL(fadt.resetRegister.space, ACPI_SPACE_IO);
    CHECK_EQUAL(fadt.resetRegister.address, 0xcf9u);
    CHECK_EQUAL(fadt.resetValue, 0xfu);
    CHECK(hasLine("ACPI: PM-Timer IO Port: 0x608\n"));
    CHECK(!hasLine("Warning"));
    CHECK(!hasLine("absent"));
}

// x86 Linux's acpi_parse_fadt's debug lines for legacy hardware missing; the 8042 bit is read from revision 3 only.
TEST(missingLegacyHardwareIsLoggedAsLinux) {
    qemuFadt();
    put16(109, FADT_NO_VGA | FADT_NO_CMOS_RTC);
    readFadt();
    CHECK(hasLine("ACPI: no legacy devices present\n"));
    CHECK(hasLine("ACPI: i8042 controller is absent\n"));
    CHECK(hasLine("ACPI: not registering RTC platform device\n"));
    CHECK(hasLine("ACPI: probing for VGA not safe\n"));
    table[8] = 2;
    readFadt();
    CHECK(!hasLine("i8042"));
}

// ACPICA trusts the length, not the revision: past its end a FADT reads as zeros, and up to ACPI 2.0's length the
// boot flags were reserved bytes firmware filled.
TEST(aShortFadtReadsAsZerosPastItsEnd) {
    qemuFadt();
    put64(140, 0x12345678);
    put32(4, 132);
    length = 132;
    readFadt();
    CHECK_EQUAL(fadt.dsdt, 0x7ffe0040u);
    CHECK_EQUAL(fadt.bootFlags, 0u);
    CHECK_EQUAL(fadt.resetRegister.address, 0xcf9u);
    length = 116;
    put32(4, 116);
    readFadt();
    CHECK_EQUAL(fadt.resetRegister.address, 0u);
    CHECK_EQUAL(fadt.resetValue, 0u);
    CHECK_EQUAL(fadt.minorRevision, 0u);
}

// ACPICA reads up to ACPI 6.1's 276 bytes, warning of the rest.
TEST(aLongFadtIsReadUpToTheLengthAcpicaKnows) {
    startFadt(300, 6);
    put16(46, 9);
    readFadt();
    CHECK_EQUAL(fadt.sciInterrupt, 9u);
    CHECK(hasWarning("FADT (revision 6) is longer than ACPI 6.1 (FADT version 6) length, ",
                     "truncating length 300 to 276"));
}

// acpi_tb_select_address: the 64-bit DSDT wins; when both are set and differ, ACPICA warns.
TEST(theDsdtsSixtyFourBitAddressWins) {
    qemuFadt();
    put64(140, 0x7ffe0040);
    readFadt();
    CHECK_EQUAL(fadt.dsdt, 0x7ffe0040u);
    CHECK(!hasLine("mismatch"));
    put64(140, 0x1'0000'0040);
    readFadt();
    CHECK_EQUAL(fadt.dsdt, 0x1'0000'0040u);
    CHECK(hasWarning("32/64X DSDT address mismatch in FADT: 0x7FFE0040/0x0000000100000040, ", "using 64-bit address"));
    put32(40, 0);
    readFadt();
    CHECK_EQUAL(fadt.dsdt, 0x1'0000'0040u);
    CHECK(!hasLine("mismatch"));
}

// acpi_tb_initialize_facs: the 32-bit FACS first, as ACPICA's default (machines failed to resume from the other).
TEST(theFacsIsTheThirtyTwoBitOneWhenSet) {
    qemuFadt();
    put64(132, 0x1'0000'0000);
    readFadt();
    CHECK_EQUAL(fadt.facs, 0x7ffe0000u);
    CHECK_EQUAL(fadt.facs32, 0x7ffe0000u);
    CHECK_EQUAL(fadt.xFacs, 0x1'0000'0000u);
    put32(36, 0);
    readFadt();
    CHECK_EQUAL(fadt.facs, 0x1'0000'0000u);
}

// acpi_tb_convert_fadt: a zero X field takes the 32-bit port; a mismatch warns and the X field wins.
TEST(thePmTimersFieldsAreReconciledAsAcpica) {
    qemuFadt();
    memset(table + 208, 0, 12);
    readFadt();
    CHECK_EQUAL(fadt.pmTimerPort, 0x608u);
    CHECK(!hasLine("Warning"));
    qemuFadt();
    putIo(208, 32, 0x808);
    readFadt();
    CHECK_EQUAL(fadt.pmTimerPort, 0x808u);
    CHECK(hasWarning("32/64X address mismatch in FADT/PmTimerBlock: 0x00000608/0x0000000000000808, ",
                     "using 64-bit address"));
    qemuFadt();
    putIo(208, 24, 0x608);
    readFadt();
    CHECK(hasLine("ACPI BIOS Warning (bug): 32/64X length mismatch in FADT/PmTimerBlock: 32/24\n"));
    CHECK(hasLine("ACPI BIOS Warning (bug): Invalid length for FADT/PmTimerBlock: 24, using default 32\n"));
}

TEST(aPmTimerWithoutItsLengthWarnsAsAcpica) {
    qemuFadt();
    table[91] = 0;
    readFadt();
    CHECK(hasWarning("Optional FADT field PmTimerBlock has valid Address but zero Length: ", "0x0000000000000608/0x0"));
}

// x86 Linux's acpi_parse_fadt: from revision 3 a timer outside I/O space is none; before, the 32-bit port only.
TEST(thePmTimersPortFollowsLinuxsRule) {
    qemuFadt();
    table[208] = 0;
    readFadt();
    CHECK_EQUAL(fadt.pmTimerPort, 0u);
    CHECK(!hasLine("PM-Timer"));
    table[8] = 2;
    readFadt();
    CHECK_EQUAL(fadt.pmTimerPort, 0x608u);
    qemuFadt();
    put32(76, 0);
    table[91] = 0;
    memset(table + 208, 0, 12);
    readFadt();
    CHECK_EQUAL(fadt.pmTimerPort, 0u);
}

// A hardware-reduced FADT has no fixed hardware: ACPICA leaves its X fields as written.
TEST(aHardwareReducedFadtsTimerIsNotConverted) {
    qemuFadt();
    put32(112, FADT_HW_REDUCED);
    memset(table + 208, 0, 12);
    readFadt();
    CHECK_EQUAL(fadt.pmTimerPort, 0u);
}

// Linux's mc146818_get_time, which reads it from revision 3 on.
TEST(theCenturyRegisterIsReadFromRevision3) {
    qemuFadt();
    table[108] = 0x32;
    readFadt();
    CHECK_EQUAL(fadt.centuryRegister, 0x32);
    table[8] = 2;
    readFadt();
    CHECK_EQUAL(fadt.centuryRegister, 0);
}

// Linux's acpi_support_online_capable reads the version from the revision and the minor version.
TEST(theVersionIsTheRevisionAndTheMinorVersion) {
    startFadt(276, 6);
    table[131] = 2;
    readFadt();
    CHECK(fadtAtLeast(&fadt, 6, 2));
    CHECK(!fadtAtLeast(&fadt, 6, 3));
    table[131] = 3;
    readFadt();
    CHECK(fadtAtLeast(&fadt, 6, 3));
    table[8] = 7;
    table[131] = 0;
    readFadt();
    CHECK(fadtAtLeast(&fadt, 6, 3));
}
