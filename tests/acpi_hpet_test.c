#include "acpi/fadt.h"
#include "acpi/hpet.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <string.h>

// An HPET table as QEMU's build_hpet writes it: block ID 0x8086a201, the registers in memory at 0xfed00000.
static uint8_t table[HPET_TABLE_SIZE];

static void store(size_t offset, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; i++) {
        table[offset + i] = (uint8_t)(value >> (8 * i));
    }
}

static void build(uint8_t space, uint64_t base) {
    memset(table, 0, sizeof(table));
    memcpy(table, "HPET", 4);
    store(36, 0x8086a201, 4);
    table[40] = space;
    table[41] = 64;
    store(44, base, 8);
    table[52] = 0;
    store(53, 0x80, 2);
    table[55] = 1;
}

static struct Collected logged;
static struct LogConsole console;

static int readHpet(struct HpetTable *hpet, size_t length, bool force) {
    logged = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &logged);
    int error = hpetTableRead(hpet, table, length, force);
    logRemoveConsole(&kernelLog, &console);
    return error;
}

TEST(hpetTableReadsItsFields) {
    build(ACPI_SPACE_MEMORY, 0xfed00000);
    struct HpetTable hpet;
    CHECK_EQUAL(readHpet(&hpet, sizeof(table), false), 0);
    CHECK_EQUAL(hpet.id, 0x8086a201u);
    CHECK_EQUAL(hpet.base, 0xfed00000u);
    CHECK_EQUAL(hpet.minimumTick, 0x80);
    CHECK_EQUAL(hpet.protection, 1);
    CHECK(strstr(logged.text, "] ACPI: HPET id: 0x8086a201 base: 0xfed00000\n") != nullptr);
}

TEST(hpetTableRefusesOneShorterThanItsFields) {
    build(ACPI_SPACE_MEMORY, 0xfed00000);
    struct HpetTable hpet;
    CHECK_EQUAL(readHpet(&hpet, HPET_TABLE_SIZE - 1, false), -EINVAL);
    CHECK_EQUAL(hpet.base, 0u);
}

// Linux's acpi_parse_hpet: "HPET timers must be located in memory."
TEST(hpetTableRefusesRegistersInIoSpace) {
    build(ACPI_SPACE_IO, 0xfed00000);
    struct HpetTable hpet;
    CHECK_EQUAL(readHpet(&hpet, sizeof(table), false), -EINVAL);
    CHECK(strstr(logged.text, "] ACPI: HPET timers must be located in memory.\n") != nullptr);
    CHECK_EQUAL(hpet.base, 0u);
}

TEST(hpetTableRefusesABaseOfZero) {
    build(ACPI_SPACE_MEMORY, 0);
    struct HpetTable hpet;
    CHECK_EQUAL(readHpet(&hpet, sizeof(table), false), -EINVAL);
    CHECK(strstr(logged.text, "] ACPI: HPET id: 0x8086a201 base: 0 is invalid\n") != nullptr);
}

// Linux mends the base shifted into the top half only when told hpet=force.
TEST(hpetTableMendsTheBogusBaseOnlyWhenForced) {
    build(ACPI_SPACE_MEMORY, HPET_BOGUS_BASE);
    struct HpetTable hpet;
    CHECK_EQUAL(readHpet(&hpet, sizeof(table), false), -EINVAL);
    // clang-format off
    CHECK(strstr(logged.text, "] ACPI: HPET id: 0x8086a201 base: 0xfed0000000000000 is bogus, try hpet=force on the "
                              "kernel command line to fix it up to 0xfed00000.\n") != nullptr);
    // clang-format on
    CHECK_EQUAL(readHpet(&hpet, sizeof(table), true), 0);
    CHECK_EQUAL(hpet.base, 0xfed00000u);
    CHECK(strstr(logged.text, "] ACPI: HPET id: 0x8086a201 base: 0xfed0000000000000 fixed up to 0xfed00000.\n") !=
          nullptr);
    CHECK(strstr(logged.text, "] ACPI: HPET id: 0x8086a201 base: 0xfed00000\n") != nullptr);
}
