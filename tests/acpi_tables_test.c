#include "acpi/tables.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Fake physical memory holding the tables, at an address like OVMF's: a map hands out its bytes, counted, so every
// test can check each map was undone and each block freed.
static constexpr uint64_t RAM_BASE = 0x7ffe0000;
static uint8_t ram[64 * 1024];
static int liveMaps;
static int liveBlocks;
static bool allocationFails;

static int fakeMap(void *, uint64_t physical, size_t size, const void **address) {
    if (physical < RAM_BASE || physical - RAM_BASE > sizeof ram || size > sizeof ram - (physical - RAM_BASE)) {
        return -EFAULT;
    }
    liveMaps++;
    *address = ram + (physical - RAM_BASE);
    return 0;
}

static void fakeUnmap(void *, const void *) {
    liveMaps--;
}

static void *fakeAllocate(void *, size_t size) {
    if (allocationFails) {
        return nullptr;
    }
    liveBlocks++;
    return testGrow(nullptr, size);
}

static void fakeFree(void *, void *block) {
    if (block != nullptr) {
        liveBlocks--;
    }
    free(block);
}

static const struct AcpiMemory MEMORY = {
    .map = fakeMap,
    .unmap = fakeUnmap,
    .allocate = fakeAllocate,
    .free = fakeFree,
};

// Where each piece lies in the fake memory: QEMU's layout under OVMF, an RSDP of revision 2 naming both roots.
static constexpr uint64_t RSDP = RAM_BASE + 0x14;
static constexpr uint64_t RSDT = RAM_BASE + 0x100;
// 4-aligned but not 8: XSDT entries are read unaligned.
static constexpr uint64_t XSDT = RAM_BASE + 0x204;
static constexpr uint64_t FACP = RAM_BASE + 0x1000;
static constexpr uint64_t APIC = RAM_BASE + 0x2000;
static constexpr uint64_t HPET = RAM_BASE + 0x3000;
static constexpr uint64_t DSDT = RAM_BASE + 0x4000;
static constexpr uint64_t FACS = RAM_BASE + 0x5000;

static uint8_t *at(uint64_t physical) {
    return ram + (physical - RAM_BASE);
}

static void put32(uint64_t physical, uint32_t value) {
    memcpy(at(physical), &value, sizeof value);
}

static void put64(uint64_t physical, uint64_t value) {
    memcpy(at(physical), &value, sizeof value);
}

static uint8_t sum(uint64_t physical, size_t length) {
    uint8_t total = 0;
    for (size_t index = 0; index < length; index++) {
        total = (uint8_t)(total + at(physical)[index]);
    }
    return total;
}

// The byte at offset set so the length bytes sum to 0.
static void fixChecksum(uint64_t physical, size_t length, size_t offset) {
    at(physical)[offset] = 0;
    at(physical)[offset] = (uint8_t)-sum(physical, length);
}

static void putRsdp(uint8_t revision, uint32_t rsdt, uint64_t xsdt) {
    memcpy(at(RSDP), "RSD PTR ", 8);
    memcpy(at(RSDP + 9), "BOCHS ", 6);
    at(RSDP)[15] = revision;
    put32(RSDP + 16, rsdt);
    put32(RSDP + 20, 36);
    put64(RSDP + 24, xsdt);
    fixChecksum(RSDP, 20, 8);
    fixChecksum(RSDP, 36, 32);
}

// A table's header as QEMU writes its own: OEM "BOCHS ", table ID "BXPC" and the signature, creator "BXPC".
static void putHeader(uint64_t physical, const char *signature, uint32_t length, uint8_t revision) {
    memset(at(physical), 0, length);
    memcpy(at(physical), signature, 4);
    put32(physical + 4, length);
    at(physical)[8] = revision;
    memcpy(at(physical + 10), "BOCHS ", 6);
    memcpy(at(physical + 16), "BXPC", 4);
    memcpy(at(physical + 20), signature, 4);
    put32(physical + 24, 1);
    memcpy(at(physical + 28), "BXPC", 4);
    put32(physical + 32, 1);
    fixChecksum(physical, length, 9);
}

static void putRoot(uint64_t physical, const char *signature, size_t entrySize, const uint64_t *entries, size_t count) {
    putHeader(physical, signature, (uint32_t)(ACPI_HEADER_SIZE + entrySize * count), 1);
    for (size_t index = 0; index < count; index++) {
        memcpy(at(physical + ACPI_HEADER_SIZE + entrySize * index), &entries[index], entrySize);
    }
    fixChecksum(physical, ACPI_HEADER_SIZE + entrySize * count, 9);
}

static const uint64_t TABLES[] = {FACP, APIC, HPET};

static void fakeFirmware(void) {
    memset(ram, 0, sizeof ram);
    putHeader(FACP, "FACP", 244, 3);
    putHeader(APIC, "APIC", 120, 3);
    putHeader(HPET, "HPET", 56, 1);
    putRoot(RSDT, "RSDT", 4, TABLES, 3);
    putRoot(XSDT, "XSDT", 8, TABLES, 3);
    putRsdp(2, (uint32_t)RSDT, XSDT);
}

// The FADT naming a DSDT and the FACS, as QEMU's does through its 32-bit fields; the FACS's bytes sum to anything, as
// it has no checksum.
static void fadtNames(uint32_t facs32, uint64_t xFacs) {
    put32(FACP + 36, facs32);
    put32(FACP + 40, (uint32_t)DSDT);
    put64(FACP + 132, xFacs);
    fixChecksum(FACP, 244, 9);
    putHeader(DSDT, "DSDT", 0x100, 1);
    memset(at(FACS), 0x5a, 64);
    memcpy(at(FACS), "FACS", 4);
    put32(FACS + 4, 64);
}

static struct Collected logged;
static struct LogConsole console;
static struct AcpiTables tables;

static int readTables(bool useRsdt) {
    logged = (struct Collected){0};
    liveMaps = 0;
    liveBlocks = 0;
    allocationFails = false;
    collectFromNow(&kernelLog, &console, &logged);
    int error = acpiTablesRead(&tables, &MEMORY, RSDP, useRsdt);
    logRemoveConsole(&kernelLog, &console);
    return error;
}

static bool hasLine(const char *line) {
    return strstr(logged.text, line) != nullptr;
}

static void finish(void) {
    acpiTablesFree(&tables);
    CHECK_EQUAL(liveMaps, 0);
    CHECK_EQUAL(liveBlocks, 0);
}

TEST(theXsdtsTablesAreListedInItsOrder) {
    fakeFirmware();
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(tables.usesXsdt);
    CHECK_EQUAL(tables.rsdpRevision, 2u);
    REQUIRE_EQUAL(tables.count, 3u);
    CHECK_EQUAL(tables.list[0].physical, FACP);
    CHECK_EQUAL(tables.list[1].physical, APIC);
    CHECK_EQUAL(tables.list[2].physical, HPET);
    CHECK(memcmp(tables.list[1].header.signature, "APIC", 4) == 0);
    CHECK_EQUAL(tables.list[1].header.length, 120u);
    CHECK_EQUAL(liveMaps, 0);
    finish();
}

// acpi_tb_print_table_header's lines, as Linux's boot log shows QEMU's tables.
TEST(eachTableIsLoggedAsLinux) {
    fakeFirmware();
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(hasLine("ACPI: RSDP 0x000000007FFE0014 000024 (v02 BOCHS )\n"));
    CHECK(hasLine("ACPI: XSDT 0x000000007FFE0204 00003C (v01 BOCHS  BXPCXSDT 00000001 BXPC 00000001)\n"));
    CHECK(hasLine("ACPI: FACP 0x000000007FFE1000 0000F4 (v03 BOCHS  BXPCFACP 00000001 BXPC 00000001)\n"));
    CHECK(hasLine("ACPI: APIC 0x000000007FFE2000 000078 (v03 BOCHS  BXPCAPIC 00000001 BXPC 00000001)\n"));
    CHECK(hasLine("ACPI: HPET 0x000000007FFE3000 000038 (v01 BOCHS  BXPCHPET 00000001 BXPC 00000001)\n"));
    CHECK(strstr(logged.text, "RSDP") < strstr(logged.text, "XSDT"));
    CHECK(strstr(logged.text, "XSDT") < strstr(logged.text, "FACP"));
    CHECK(strstr(logged.text, "FACP") < strstr(logged.text, "HPET"));
    finish();
}

// ACPI 1.0's RSDP is 20 bytes, its own checksum only: what follows is not its, and is not read.
TEST(aRevisionZeroRsdpNamesTheRsdt) {
    fakeFirmware();
    putRsdp(0, (uint32_t)RSDT, XSDT);
    at(RSDP)[32] ^= 0x55;
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(!tables.usesXsdt);
    CHECK_EQUAL(tables.count, 3u);
    CHECK(hasLine("ACPI: RSDP 0x000000007FFE0014 000014 (v00 BOCHS )\n"));
    CHECK(hasLine("ACPI: RSDT 0x000000007FFE0100 000030 (v01 BOCHS  BXPCRSDT 00000001 BXPC 00000001)\n"));
    finish();
}

// Linux's acpi=rsdt.
TEST(theRsdtCanBeAskedFor) {
    fakeFirmware();
    REQUIRE_EQUAL(readTables(true), 0);
    CHECK(!tables.usesXsdt);
    CHECK_EQUAL(tables.count, 3u);
    finish();
}

TEST(aRevisionTwoRsdpWithoutAnXsdtNamesTheRsdt) {
    fakeFirmware();
    putRsdp(2, (uint32_t)RSDT, 0);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(!tables.usesXsdt);
    finish();
}

TEST(noRsdpIsEnodev) {
    fakeFirmware();
    logged = (struct Collected){0};
    CHECK_EQUAL(acpiTablesRead(&tables, &MEMORY, 0, false), -ENODEV);
    CHECK_EQUAL(tables.count, 0u);
    acpiTablesFree(&tables);
}

// The RSDP is the one piece Linux, FreeBSD and ACPICA refuse outright when its checksums or signature are wrong.
TEST(aBadRsdpIsRefused) {
    fakeFirmware();
    at(RSDP)[0] = 'X';
    CHECK_EQUAL(readTables(false), -EINVAL);
    CHECK(hasLine("ACPI: RSDP at 0x7ffe0014 refused: no \"RSD PTR \" signature\n"));
    fakeFirmware();
    at(RSDP + 9)[0] ^= 1;
    CHECK_EQUAL(readTables(false), -EINVAL);
    CHECK(hasLine("refused: bad checksum\n"));
    fakeFirmware();
    at(RSDP + 24)[0] ^= 1;
    fixChecksum(RSDP, 20, 8);
    CHECK_EQUAL(readTables(false), -EINVAL);
    CHECK(hasLine("refused: bad extended checksum\n"));
    CHECK_EQUAL(tables.count, 0u);
    finish();
}

// ACPICA has no fallback from a broken XSDT; Linux keeps a quirk list for such machines. Falling back to the RSDT the
// firmware also gave runs them all.
TEST(aBrokenXsdtFallsBackToTheRsdt) {
    fakeFirmware();
    memcpy(at(XSDT), "XSDX", 4);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(!tables.usesXsdt);
    CHECK_EQUAL(tables.count, 3u);
    CHECK(hasLine("ACPI: XSDT at 0x7ffe0204 refused: not an XSDT; using the RSDT\n"));
    finish();
}

TEST(aRootTableTooShortForOneEntryIsRefused) {
    fakeFirmware();
    putRoot(RSDT, "RSDT", 4, TABLES, 0);
    CHECK_EQUAL(readTables(true), -EINVAL);
    CHECK(hasLine("ACPI: RSDT at 0x7ffe0100 refused: length 36, no room for an entry\n"));
    finish();
}

// A garbage length would map gigabytes: refused past the roof.
TEST(aRootTablePastTheRoofIsRefused) {
    fakeFirmware();
    put32(RSDT + 4, ACPI_TABLE_SIZE_MOST + 1);
    CHECK_EQUAL(readTables(true), -EINVAL);
    CHECK(hasLine("refused: length 16777217, past the roof of 16777216\n"));
    finish();
}

// The entries a length holds, rounded down, as uACPI: the tail byte is not an entry.
TEST(aRootLengthIsRoundedDownToWholeEntries) {
    fakeFirmware();
    put32(RSDT + 4, ACPI_HEADER_SIZE + 4 * 3 - 1);
    fixChecksum(RSDT, ACPI_HEADER_SIZE + 4 * 3 - 1, 9);
    REQUIRE_EQUAL(readTables(true), 0);
    CHECK_EQUAL(tables.count, 2u);
    finish();
}

// A checksum only warns, as Linux, FreeBSD and uACPI: firmware with a bad sum boots everywhere else.
TEST(aBadRootChecksumWarnsAsLinux) {
    fakeFirmware();
    at(XSDT)[9] ^= 0x01;
    uint8_t stored = at(XSDT)[9];
    REQUIRE_EQUAL(readTables(false), 0);
    char line[128];
    snprintf(line, sizeof line,
             "ACPI BIOS Warning (bug): Incorrect checksum in table [XSDT] - 0x%02X, should be 0x%02X\n", stored,
             (unsigned)(uint8_t)(stored ^ 0x01));
    CHECK(hasLine(line));
    CHECK_EQUAL(tables.count, 3u);
    finish();
}

// Null entries are skipped, as ACPICA; a header shorter than itself, or past the roof, or out of reach, is dropped
// with a warning, and the rest are kept.
TEST(badEntriesAreDroppedAndTheRestKept) {
    fakeFirmware();
    const uint64_t entries[] = {FACP, 0, APIC, RAM_BASE + 0x9000, RAM_BASE + 0x200000, HPET};
    putHeader(RAM_BASE + 0x9000, "SSDT", 64, 1);
    put32(RAM_BASE + 0x9000 + 4, 35);
    putRoot(XSDT, "XSDT", 8, entries, 6);
    REQUIRE_EQUAL(readTables(false), 0);
    REQUIRE_EQUAL(tables.count, 3u);
    CHECK_EQUAL(tables.list[2].physical, HPET);
    CHECK(hasLine("ACPI: [SSDT] at 0x7ffe9000 dropped: length 35, shorter than its header\n"));
    CHECK(hasLine("ACPI: table at 0x801e0000 dropped: not mapped (error -14)\n"));
    CHECK(!hasLine("table at 0 dropped"));
    finish();
}

// acpi_tb_fix_string: a character that does not print shows as '?', and a 0 ends the field.
TEST(unprintableHeaderCharactersShowAsQuestionMarks) {
    fakeFirmware();
    memcpy(at(HPET + 10), "AB\x01" "D\0F", 6);
    fixChecksum(HPET, 56, 9);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(hasLine("ACPI: HPET 0x000000007FFE3000 000038 (v01 AB?D   BXPCHPET 00000001 BXPC 00000001)\n"));
    finish();
}

TEST(runningOutOfMemoryIsEnomem) {
    fakeFirmware();
    logged = (struct Collected){0};
    liveMaps = 0;
    liveBlocks = 0;
    allocationFails = true;
    CHECK_EQUAL(acpiTablesRead(&tables, &MEMORY, RSDP, false), -ENOMEM);
    allocationFails = false;
    finish();
}

// Two instances of a signature, found by their number, as Linux's acpi_get_table.
TEST(tablesAreFoundBySignatureAndInstance) {
    fakeFirmware();
    const uint64_t entries[] = {FACP, RAM_BASE + 0x9000, APIC, RAM_BASE + 0xa000};
    putHeader(RAM_BASE + 0x9000, "SSDT", 64, 1);
    putHeader(RAM_BASE + 0xa000, "SSDT", 80, 1);
    putRoot(XSDT, "XSDT", 8, entries, 4);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK_EQUAL(acpiTableFind(&tables, "SSDT", 0)->physical, RAM_BASE + 0x9000);
    CHECK_EQUAL(acpiTableFind(&tables, "SSDT", 1)->physical, RAM_BASE + 0xa000);
    CHECK(acpiTableFind(&tables, "SSDT", 2) == nullptr);
    CHECK(acpiTableFind(&tables, "MCFG", 0) == nullptr);
    finish();
}

// A table is mapped whole when used, and its checksum checked then, as Linux and uACPI check it on first use.
TEST(aMappedTableIsWholeAndItsChecksumWarnsOnce) {
    fakeFirmware();
    at(APIC)[100] ^= 0x10;
    REQUIRE_EQUAL(readTables(false), 0);
    struct AcpiTable *apic = acpiTableFind(&tables, "APIC", 0);
    collectFromNow(&kernelLog, &console, &logged);
    const uint8_t *bytes = nullptr;
    REQUIRE_EQUAL(acpiTableMap(&tables, apic, (const void **)&bytes), 0);
    CHECK(bytes == at(APIC));
    CHECK_EQUAL(liveMaps, 1);
    acpiTableUnmap(&tables, bytes);
    CHECK(hasLine("Incorrect checksum in table [APIC] - "));
    logged = (struct Collected){0};
    REQUIRE_EQUAL(acpiTableMap(&tables, apic, (const void **)&bytes), 0);
    acpiTableUnmap(&tables, bytes);
    logRemoveConsole(&kernelLog, &console);
    CHECK_EQUAL(logged.length, 0u);
    finish();
}

// ACPICA's acpi_tb_parse_fadt runs as the list reaches the FADT, so the DSDT and FACS come right after it, in the list
// and in the log, the FACS's line without the brackets it has no fields for.
TEST(theTablesTheFadtNamesFollowIt) {
    fakeFirmware();
    fadtNames((uint32_t)FACS, 0);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(tables.haveFadt);
    CHECK_EQUAL(tables.fadt.dsdt, DSDT);
    REQUIRE_EQUAL(tables.count, 5u);
    CHECK_EQUAL(tables.list[0].physical, FACP);
    CHECK_EQUAL(tables.list[1].physical, DSDT);
    CHECK_EQUAL(tables.list[2].physical, FACS);
    CHECK_EQUAL(tables.list[3].physical, APIC);
    CHECK(hasLine("ACPI: DSDT 0x000000007FFE4000 000100 (v01 BOCHS  BXPCDSDT 00000001 BXPC 00000001)\n"));
    CHECK(hasLine("ACPI: FACS 0x000000007FFE5000 000040\n"));
    CHECK(strstr(logged.text, "FACP") < strstr(logged.text, "DSDT"));
    CHECK(strstr(logged.text, "DSDT") < strstr(logged.text, "FACS"));
    CHECK(strstr(logged.text, "FACS") < strstr(logged.text, "APIC"));
    CHECK(!hasLine("Warning"));
    finish();
}

// Linux lists both FACS addresses when both are set, even when equal: its check for duplicates is off at boot.
TEST(bothFacsAddressesAreListedAsLinux) {
    fakeFirmware();
    fadtNames((uint32_t)FACS, FACS);
    REQUIRE_EQUAL(readTables(false), 0);
    REQUIRE_EQUAL(tables.count, 6u);
    CHECK_EQUAL(tables.list[2].physical, FACS);
    CHECK_EQUAL(tables.list[3].physical, FACS);
    finish();
}

// ACPICA's acpi_ut_verify_checksum skips the FACS: it has no checksum.
TEST(theFacsChecksumIsNotChecked) {
    fakeFirmware();
    fadtNames((uint32_t)FACS, 0);
    REQUIRE_EQUAL(readTables(false), 0);
    collectFromNow(&kernelLog, &console, &logged);
    const uint8_t *bytes = nullptr;
    REQUIRE_EQUAL(acpiTableMap(&tables, acpiTableFind(&tables, "FACS", 0), (const void **)&bytes), 0);
    acpiTableUnmap(&tables, bytes);
    logRemoveConsole(&kernelLog, &console);
    CHECK(!hasLine("checksum"));
    finish();
}

// Only the first FADT is read; one the firmware cannot reach leaves the kernel without one, and the rest listed.
TEST(onlyTheFirstFadtIsRead) {
    fakeFirmware();
    fadtNames((uint32_t)FACS, 0);
    putHeader(RAM_BASE + 0x9000, "FACP", 244, 3);
    const uint64_t entries[] = {FACP, RAM_BASE + 0x9000, APIC};
    putRoot(XSDT, "XSDT", 8, entries, 3);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK_EQUAL(tables.count, 5u);
    CHECK_EQUAL(tables.fadt.dsdt, DSDT);
    finish();
}

TEST(withoutAFadtTheKernelHasNone) {
    fakeFirmware();
    const uint64_t entries[] = {APIC, HPET};
    putRoot(XSDT, "XSDT", 8, entries, 2);
    REQUIRE_EQUAL(readTables(false), 0);
    CHECK(!tables.haveFadt);
    CHECK_EQUAL(tables.count, 2u);
    finish();
}
