#include "acpi/hpet.h"

#include "acpi/fadt.h"
#include "lib/bytes.h"
#include "lib/errno.h"
#define LOG_PREFIX "ACPI: "
#include "log/log.h"

static constexpr size_t ID = 36;
static constexpr size_t BASE = 40;
static constexpr size_t NUMBER = 52;
static constexpr size_t MINIMUM_TICK = 53;
static constexpr size_t PROTECTION = 55;

int hpetTableRead(struct HpetTable *hpet, const uint8_t *bytes, size_t length, bool force) {
    *hpet = (struct HpetTable){0};
    if (length < HPET_TABLE_SIZE) {
        logWarning("HPET table of %zu bytes, shorter than its fields", length);
        return -EINVAL;
    }
    struct AcpiAddress base = acpiAddressAt(bytes + BASE);
    uint32_t id = load32(bytes + ID);
    if (base.space != ACPI_SPACE_MEMORY) {
        logWarning("HPET timers must be located in memory.");
        return -EINVAL;
    }
    if (base.address == 0) {
        logWarning("HPET id: %#x base: %#llx is invalid", (unsigned)id, (unsigned long long)base.address);
        return -EINVAL;
    }
    if (base.address == HPET_BOGUS_BASE) {
        if (!force) {
            // clang-format off
            logWarning("HPET id: %#x base: 0xfed0000000000000 is bogus, try hpet=force on the kernel command line "
                       "to fix it up to 0xfed00000.", (unsigned)id);
            // clang-format on
            return -EINVAL;
        }
        logWarning("HPET id: %#x base: 0xfed0000000000000 fixed up to 0xfed00000.", (unsigned)id);
        base.address >>= 32;
    }
    *hpet = (struct HpetTable){
        .id = id,
        .base = base.address,
        .number = bytes[NUMBER],
        .minimumTick = load16(bytes + MINIMUM_TICK),
        .protection = bytes[PROTECTION],
    };
    logInfo("HPET id: %#x base: %#llx", (unsigned)id, (unsigned long long)hpet->base);
    return 0;
}
