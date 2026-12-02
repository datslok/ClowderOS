#include "acpi/madt.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

// MADTs built by hand: a 44-byte header, then entries appended as the firmware lays them out.
static uint8_t table[4096];
static size_t length;
static int liveBlocks;
static bool allocationFails;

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

static const struct AcpiMemory MEMORY = {.allocate = fakeAllocate, .free = fakeFree};

static void put(const void *bytes, size_t size) {
    memcpy(table + length, bytes, size);
    length += size;
}

// The header: QEMU's local APIC address and PCAT_COMPAT, as QEMU writes them.
static void startMadt(void) {
    memset(table, 0, sizeof table);
    memcpy(table, "APIC", 4);
    table[8] = 3;
    uint32_t address = 0xfee00000;
    uint32_t flags = 1;
    memcpy(table + 36, &address, 4);
    memcpy(table + 40, &flags, 4);
    length = 44;
}

static void localApic(uint8_t acpiId, uint8_t apicId, uint32_t flags) {
    uint8_t entry[8] = {0, 8, acpiId, apicId};
    memcpy(entry + 4, &flags, 4);
    put(entry, sizeof entry);
}

static void x2Apic(uint32_t apicId, uint32_t flags, uint32_t uid) {
    uint8_t entry[16] = {9, 16};
    memcpy(entry + 4, &apicId, 4);
    memcpy(entry + 8, &flags, 4);
    memcpy(entry + 12, &uid, 4);
    put(entry, sizeof entry);
}

static void ioApic(uint8_t id, uint32_t address, uint32_t gsiBase) {
    uint8_t entry[12] = {1, 12, id};
    memcpy(entry + 4, &address, 4);
    memcpy(entry + 8, &gsiBase, 4);
    put(entry, sizeof entry);
}

static void sourceOverride(uint8_t irq, uint32_t gsi, uint16_t flags) {
    uint8_t entry[10] = {2, 10, 0, irq};
    memcpy(entry + 4, &gsi, 4);
    memcpy(entry + 8, &flags, 2);
    put(entry, sizeof entry);
}

static void nmiSource(uint16_t flags, uint32_t gsi) {
    uint8_t entry[8] = {3, 8};
    memcpy(entry + 2, &flags, 2);
    memcpy(entry + 4, &gsi, 4);
    put(entry, sizeof entry);
}

static void localApicNmi(uint8_t acpiId, uint16_t flags, uint8_t lint) {
    uint8_t entry[6] = {4, 6, acpiId};
    memcpy(entry + 3, &flags, 2);
    entry[5] = lint;
    put(entry, sizeof entry);
}

static void x2ApicNmi(uint32_t uid, uint16_t flags, uint8_t lint) {
    uint8_t entry[12] = {0xa, 12};
    memcpy(entry + 2, &flags, 2);
    memcpy(entry + 4, &uid, 4);
    entry[8] = lint;
    put(entry, sizeof entry);
}

static void addressOverride(uint64_t address) {
    uint8_t entry[12] = {5, 12};
    memcpy(entry + 4, &address, 8);
    put(entry, sizeof entry);
}

static constexpr uint32_t ENABLED = 1;
static constexpr uint32_t ONLINE_CAPABLE = 2;

// QEMU's MADT for -smp 4,maxcpus=8: every possible CPU listed, the absent ones disabled, one IOAPIC, IRQ 0 on GSI 2,
// the PCI IRQs level and active high, LINT1 the NMI on every CPU.
static void qemuMadt(void) {
    startMadt();
    for (uint8_t cpu = 0; cpu < 8; cpu++) {
        localApic(cpu, cpu, cpu < 4 ? ENABLED : 0);
    }
    ioApic(0, 0xfec00000, 0);
    sourceOverride(0, 2, 0);
    sourceOverride(5, 5, 0xd);
    sourceOverride(9, 9, 0xd);
    sourceOverride(10, 10, 0xd);
    sourceOverride(11, 11, 0xd);
    localApicNmi(0xff, 0, 1);
}

static const struct MadtRules QEMU = {.hypervisor = true};
static const struct MadtRules NATIVE = {};
static const struct MadtRules ACPI_6_3 = {.onlineCapable = true, .hypervisor = true};

static struct Collected logged;
static struct LogConsole console;
static struct Madt madt;

// Read at Linux's debug level, so the debug lines show too.
static int readMadt(const struct MadtRules *rules) {
    logged = (struct Collected){0};
    liveBlocks = 0;
    int level = kernelLog.consoleLevel;
    kernelLog.consoleLevel = LOG_CONSOLE_LEVEL_DEBUG;
    collectFromNow(&kernelLog, &console, &logged);
    int error = madtRead(&madt, table, length, rules, &MEMORY);
    logRemoveConsole(&kernelLog, &console);
    kernelLog.consoleLevel = level;
    return error;
}

static bool hasLine(const char *line) {
    return strstr(logged.text, line) != nullptr;
}

static const char *find(const char *line) {
    const char *found = strstr(logged.text, line);
    return found != nullptr ? found : logged.text + logged.length;
}

static void finish(void) {
    madtFree(&madt, &MEMORY);
    CHECK_EQUAL(liveBlocks, 0);
}

TEST(qemusMadtGivesItsCpusAndInterrupts) {
    qemuMadt();
    REQUIRE_EQUAL(readMadt(&QEMU), 0);
    CHECK_EQUAL(madt.localApicAddress, 0xfee00000u);
    CHECK(madt.pcatCompat);
    REQUIRE_EQUAL(madt.cpuCount, 8u);
    CHECK_EQUAL(madt.enabledCount, 4u);
    CHECK_EQUAL(madt.cpus[3].apicId, 3u);
    CHECK(madt.cpus[3].enabled);
    CHECK(!madt.cpus[4].enabled);
    REQUIRE_EQUAL(madt.ioApicCount, 1u);
    CHECK_EQUAL(madt.ioApics[0].address, 0xfec00000u);
    REQUIRE_EQUAL(madt.overrideCount, 5u);
    CHECK_EQUAL(madt.overrides[0].sourceIrq, 0u);
    CHECK_EQUAL(madt.overrides[0].gsi, 2u);
    CHECK_EQUAL(madt.overrides[2].flags, 0xdu);
    REQUIRE_EQUAL(madt.localNmiCount, 1u);
    CHECK_EQUAL(madt.localNmis[0].acpiId, MADT_ALL_CPUS);
    CHECK_EQUAL(madt.localNmis[0].lint, 1u);
    finish();
}

// acpi_table_print_madt_entry's lines, as Linux's boot log shows QEMU's MADT.
TEST(qemusMadtIsLoggedAsLinux) {
    qemuMadt();
    REQUIRE_EQUAL(readMadt(&QEMU), 0);
    CHECK(hasLine("ACPI: Local APIC address 0xfee00000\n"));
    CHECK(hasLine("ACPI: LAPIC (acpi_id[0x00] lapic_id[0x00] enabled)\n"));
    CHECK(hasLine("ACPI: LAPIC (acpi_id[0x07] lapic_id[0x07] disabled)\n"));
    CHECK(hasLine("ACPI: LAPIC_NMI (acpi_id[0xff] dfl dfl lint[0x1])\n"));
    CHECK(hasLine("ACPI: IOAPIC (id[0x00] address[0xfec00000] gsi_base[0])\n"));
    CHECK(hasLine("ACPI: INT_SRC_OVR (bus 0 bus_irq 0 global_irq 2 dfl dfl)\n"));
    CHECK(hasLine("ACPI: INT_SRC_OVR (bus 0 bus_irq 9 global_irq 9 high level)\n"));
    CHECK(hasLine("ACPI: Using ACPI (MADT) for SMP configuration information\n"));
    CHECK(hasLine("CPU topo: Allowing 4 present CPUs plus 4 hotplug CPUs\n"));
    finish();
}

// Linux's passes over the MADT, one a kind: the address override, the CPUs, the NMIs (x2APIC's first), the IOAPICs,
// the overrides, the NMI sources.
TEST(linesComeInLinuxsOrder) {
    startMadt();
    nmiSource(0, 7);
    sourceOverride(0, 2, 0);
    ioApic(0, 0xfec00000, 0);
    localApicNmi(0xff, 0, 1);
    x2ApicNmi(MADT_ALL_CPUS, 0, 1);
    localApic(0, 0, ENABLED);
    addressOverride(0xfee00000);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    const char *order[] = {"LAPIC_ADDR_OVR", "LAPIC (",     "X2APIC_NMI", "LAPIC_NMI",
                           "IOAPIC (",       "INT_SRC_OVR", "NMI_SRC"};
    for (size_t index = 1; index < sizeof order / sizeof order[0]; index++) {
        CHECK(find(order[index - 1]) < find(order[index]));
    }
    CHECK(hasLine("ACPI: X2APIC_NMI (uid[0xffffffff] dfl dfl lint[0x1])\n"));
    CHECK(hasLine("ACPI: NMI_SRC (dfl dfl global_irq 7)\n"));
    finish();
}

// On a real machine before ACPI 6.3, a disabled CPU is one that is not there: Linux skips it.
TEST(onRealHardwareADisabledCpuIsSkipped) {
    qemuMadt();
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    CHECK_EQUAL(madt.cpuCount, 4u);
    CHECK_EQUAL(madt.enabledCount, 4u);
    CHECK(hasLine("CPU topo: Allowing 4 present CPUs plus 0 hotplug CPUs\n"));
    finish();
}

// From ACPI 6.3 the Online Capable bit says which disabled CPUs can come later; the rest are ignored, as the spec says.
TEST(fromAcpi63OnlyOnlineCapableCpusMayComeLater) {
    startMadt();
    localApic(0, 0, ENABLED);
    localApic(1, 1, ONLINE_CAPABLE);
    localApic(2, 2, 0);
    REQUIRE_EQUAL(readMadt(&ACPI_6_3), 0);
    REQUIRE_EQUAL(madt.cpuCount, 2u);
    CHECK_EQUAL(madt.cpus[1].apicId, 1u);
    CHECK(!madt.cpus[1].enabled);
    finish();
}

// APIC ID 0xff in a local APIC entry, and 0xffffffff in an x2APIC entry, are no CPU.
TEST(invalidApicIdsAreSkipped) {
    startMadt();
    localApic(0, 0, ENABLED);
    localApic(1, 0xff, ENABLED);
    x2Apic(0xffffffff, ENABLED, 2);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    CHECK_EQUAL(madt.cpuCount, 1u);
    finish();
}

// An Ivy Bridge-EP listed each CPU in both kinds of entry: with usable local APIC entries, x2APIC entries below 0xff
// are skipped, as the spec says they must not exist; IDs from 0xff on are kept.
TEST(x2apicEntriesBelowFfDuplicateLocalApicOnes) {
    startMadt();
    localApic(0, 0, ENABLED);
    localApic(1, 1, ENABLED);
    x2Apic(0, ENABLED, 0);
    x2Apic(1, ENABLED, 1);
    // Below 0xff and named by no local entry: skipped all the same, not only as a repeat.
    x2Apic(5, ENABLED, 5);
    x2Apic(0x100, ENABLED, 0x10);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    REQUIRE_EQUAL(madt.cpuCount, 3u);
    CHECK_EQUAL(madt.cpus[2].apicId, 0x100u);
    CHECK_EQUAL(madt.cpus[2].acpiId, 0x10u);
    CHECK(hasLine("ACPI: X2APIC (apic_id[0x100] uid[0x10] enabled)\n"));
    finish();
}

// Without local APIC entries, x2APIC entries name every CPU, small IDs too; one with all 0xff local entries counts as
// without (Linux d5a10b976ecb).
TEST(withoutLocalApicEntriesX2apicEntriesNameTheCpus) {
    startMadt();
    localApic(0, 0xff, ENABLED);
    x2Apic(0, ENABLED, 0);
    x2Apic(1, ENABLED, 1);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    CHECK_EQUAL(madt.cpuCount, 2u);
    finish();
}

// An APIC ID listed twice is one CPU, present if either entry says so.
TEST(aRepeatedApicIdIsOneCpu) {
    startMadt();
    localApic(0, 0, ENABLED);
    localApic(1, 1, 0);
    localApic(2, 1, ENABLED);
    REQUIRE_EQUAL(readMadt(&QEMU), 0);
    REQUIRE_EQUAL(madt.cpuCount, 2u);
    CHECK(madt.cpus[1].enabled);
    CHECK_EQUAL(madt.enabledCount, 2u);
    finish();
}

TEST(theAddressOverrideReplacesTheLocalApicAddress) {
    startMadt();
    localApic(0, 0, ENABLED);
    addressOverride(0x1fee00000);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    CHECK_EQUAL(madt.localApicAddress, 0x1fee00000u);
    CHECK(hasLine("ACPI: LAPIC_ADDR_OVR (address[0x1fee00000])\n"));
    finish();
}

// Linux's warnings, the entries kept: reserved bits in an override's flags, an NMI not on LINT1.
TEST(oddFlagsAndPinsWarnAsLinux) {
    startMadt();
    localApic(0, 0, ENABLED);
    sourceOverride(9, 9, 0x1d);
    localApicNmi(0xff, 0, 0);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    CHECK(hasLine("ACPI: INT_SRC_OVR unexpected reserved flags: 0x10\n"));
    CHECK(hasLine("ACPI: NMI not connected to LINT 1!\n"));
    CHECK_EQUAL(madt.overrideCount, 1u);
    finish();
}

// Types this kernel does not use (OEM's, another architecture's) are stepped over by their length.
TEST(otherEntryTypesAreSkipped) {
    startMadt();
    uint8_t oem[6] = {0x80, 6};
    put(oem, sizeof oem);
    localApic(0, 0, ENABLED);
    REQUIRE_EQUAL(readMadt(&NATIVE), 0);
    CHECK_EQUAL(madt.cpuCount, 1u);
    finish();
}

// The walk's guards: Linux's BAD_MADT_ENTRY, and the zero length that loops other kernels forever. A bad MADT is
// refused whole, as Linux refuses it, and nothing is kept.
TEST(aBrokenMadtIsRefused) {
    startMadt();
    localApic(0, 0, ENABLED);
    uint8_t zero[2] = {0x80, 0};
    put(zero, sizeof zero);
    CHECK_EQUAL(readMadt(&NATIVE), -EINVAL);
    CHECK(hasLine("ACPI: MADT refused: an entry of length 0 at offset 52\n"));
    CHECK_EQUAL(madt.cpuCount, 0u);
    finish();

    startMadt();
    ioApic(0, 0xfec00000, 0);
    table[45] = 8;
    CHECK_EQUAL(readMadt(&NATIVE), -EINVAL);
    CHECK(hasLine("ACPI: MADT refused: a type 1 entry of length 8, shorter than its 12 bytes, at offset 44\n"));
    finish();

    startMadt();
    localApic(0, 0, ENABLED);
    length -= 1;
    CHECK_EQUAL(readMadt(&NATIVE), -EINVAL);
    CHECK(hasLine("ACPI: MADT refused: an entry running past the table's end at offset 44\n"));
    finish();

    startMadt();
    length = 43;
    CHECK_EQUAL(readMadt(&NATIVE), -EINVAL);
    CHECK(hasLine("ACPI: MADT refused: length 43, shorter than its header\n"));
    finish();
}

TEST(runningOutOfMemoryIsEnomem) {
    qemuMadt();
    allocationFails = true;
    CHECK_EQUAL(readMadt(&QEMU), -ENOMEM);
    allocationFails = false;
    finish();
}
