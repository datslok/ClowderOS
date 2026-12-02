#include "acpi/dmar.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <string.h>

// A DMAR's fixed part as a Kaby Lake laptop's might be: width 39 bits (stored 38), remapping and the opt-out.
static uint8_t table[DMAR_HEADER_SIZE];

static void build(uint8_t storedWidth, uint8_t flags) {
    memset(table, 0, sizeof(table));
    memcpy(table, "DMAR", 4);
    table[36] = storedWidth;
    table[37] = flags;
}

static struct Collected logged;
static struct LogConsole console;

static int readDmar(struct Dmar *dmar, size_t length) {
    logged = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &logged);
    int error = dmarRead(dmar, table, length);
    logRemoveConsole(&kernelLog, &console);
    return error;
}

TEST(dmarReadsWidthAndFlags) {
    build(38, DMAR_INTR_REMAP | DMAR_X2APIC_OPT_OUT);
    struct Dmar dmar;
    CHECK_EQUAL(readDmar(&dmar, sizeof(table)), 0);
    CHECK_EQUAL(dmar.hostAddressWidth, 39u);
    CHECK((dmar.flags & DMAR_X2APIC_OPT_OUT) != 0);
    CHECK(strstr(logged.text, "] DMAR: Host address width 39\n") != nullptr);
}

TEST(dmarRefusesAShortTable) {
    build(38, DMAR_X2APIC_OPT_OUT);
    struct Dmar dmar;
    CHECK_EQUAL(readDmar(&dmar, DMAR_HEADER_SIZE - 1), -EINVAL);
    CHECK_EQUAL(dmar.flags, 0);
}

// Linux's parse_dmar_table: a stored width below PAGE_SHIFT - 1 is refused.
TEST(dmarRefusesAWidthBelowAPage) {
    build(10, DMAR_X2APIC_OPT_OUT);
    struct Dmar dmar;
    CHECK_EQUAL(readDmar(&dmar, sizeof(table)), -EINVAL);
    CHECK(strstr(logged.text, "] DMAR: Invalid DMAR haw\n") != nullptr);
    CHECK_EQUAL(dmar.flags, 0);
    build(11, 0);
    CHECK_EQUAL(readDmar(&dmar, sizeof(table)), 0);
    CHECK_EQUAL(dmar.hostAddressWidth, 12u);
}
