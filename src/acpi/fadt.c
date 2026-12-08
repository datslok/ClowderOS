// The FADT read as ACPICA's acpi_tb_create_local_fadt: copied into a zeroed full-size FADT, then its 32-bit and 64-bit
// fields reconciled, each warning in ACPICA's words.
#define LOG_PREFIX "ACPI: "

#include "acpi/fadt.h"

#include "acpi/tables.h"
#include "lib/bytes.h"
#include "lib/memory.h"
#include "log/log.h"

// The fields' offsets (Table 5.9).
static constexpr size_t FIRMWARE_CTRL = 36;
static constexpr size_t DSDT = 40;
static constexpr size_t SCI_INT = 46;
static constexpr size_t PM_TMR_BLK = 76;
static constexpr size_t PM_TMR_LEN = 91;
static constexpr size_t CENTURY = 108;
static constexpr size_t IAPC_BOOT_ARCH = 109;
static constexpr size_t FLAGS = 112;
static constexpr size_t RESET_REG = 116;
static constexpr size_t RESET_VALUE = 128;
static constexpr size_t MINOR_VERSION = 131;
static constexpr size_t X_FIRMWARE_CTRL = 132;
static constexpr size_t X_DSDT = 140;
static constexpr size_t X_PM_TMR_BLK = 208;

// ACPICA's ACPI_FADT_V2_SIZE: up to it, IAPC_BOOT_ARCH was ACPI 1.0's reserved bytes, which firmware filled.
static constexpr size_t FADT_V2_SIZE = 132;
// The longest FADT ACPICA knows (ACPI 6.1's, its ACPI_FADT_CONFORMANCE): a longer one is read up to it.
static constexpr size_t FADT_SIZE = 276;
// x86 Linux's FADT2_REVISION_ID: from this revision it reads the PM timer's X field, the century and the 8042 bit.
static constexpr uint8_t FADT_REVISION_X = 3;
// ACPICA's ACPI_PM_TIMER_WIDTH, the width a PM timer block has.
static constexpr uint8_t PM_TIMER_BITS = 32;

struct AcpiAddress acpiAddressAt(const uint8_t *bytes) {
    return (struct AcpiAddress){
        .space = bytes[0],
        .bitWidth = bytes[1],
        .bitOffset = bytes[2],
        .accessSize = bytes[3],
        .address = load64(bytes + 4),
    };
}

// ACPICA's acpi_tb_select_address: the 64-bit address when not 0, a mismatch warned of. Linux's
// acpi_force_32bit_fadt_addr, which takes the 32-bit one, is not offered until a machine needs it.
static uint64_t selectAddress(const char *name, uint32_t address32, uint64_t address64) {
    if (address64 == 0) {
        return address32;
    }
    if (address32 != 0 && address64 != address32) {
        logBiosWarning("32/64X %s address mismatch in FADT: 0x%08X/0x%016llX, using 64-bit address", name, address32,
                       (unsigned long long)address64);
    }
    return address64;
}

// ACPICA's acpi_tb_convert_fadt for the PM timer's block, the one register block the kernel reads (the PM1 and GPE
// blocks are uACPI's, phase 6): the 32-bit port fills a zero X field; a mismatch warns and the X field wins.
static struct AcpiAddress convertPmTimer(const uint8_t *fadt) {
    uint32_t address32 = load32(fadt + PM_TMR_BLK);
    uint8_t length = fadt[PM_TMR_LEN];
    unsigned bits = length * 8u;
    struct AcpiAddress block = acpiAddressAt(fadt + X_PM_TMR_BLK);
    if (address32 != 0 && block.address != 0) {
        if (block.address != address32) {
            logBiosWarning("32/64X address mismatch in FADT/PmTimerBlock: 0x%08X/0x%016llX, using 64-bit address",
                           address32, (unsigned long long)block.address);
        }
        if (bits <= UINT8_MAX && block.bitWidth != 0 && block.bitWidth != bits) {
            logBiosWarning("32/64X length mismatch in FADT/PmTimerBlock: %u/%u", bits, (unsigned)block.bitWidth);
        }
    }
    if (address32 != 0 && block.address == 0) {
        // ACPICA's acpi_tb_init_generic_address cuts a width past a byte to 255 bits (and errs); 32 is set after.
        block = (struct AcpiAddress){
            .space = ACPI_SPACE_IO,
            .bitWidth = (uint8_t)(bits > UINT8_MAX ? UINT8_MAX : bits),
            .address = address32,
        };
    }
    if ((block.address != 0) != (length != 0)) {
        logBiosWarning("Optional FADT field PmTimerBlock has valid %s but zero %s: 0x%016llX/0x%X",
                       length != 0 ? "Length" : "Address", length != 0 ? "Address" : "Length",
                       (unsigned long long)block.address, (unsigned)length);
    }
    return block;
}

// ACPICA's acpi_tb_setup_fadt_registers with its default widths on, as Linux runs it.
static void defaultPmTimerWidth(struct AcpiAddress *block) {
    if (block->address != 0 && block->bitWidth != PM_TIMER_BITS) {
        logBiosWarning("Invalid length for FADT/PmTimerBlock: %u, using default %u", (unsigned)block->bitWidth,
                       (unsigned)PM_TIMER_BITS);
        block->bitWidth = PM_TIMER_BITS;
    }
}

// x86 Linux's acpi_parse_fadt: from revision 3 the X field, if it is in I/O space, else the 32-bit port.
static uint32_t pmTimerPort(uint8_t revision, const struct AcpiAddress *block, uint32_t port32) {
    if (revision < FADT_REVISION_X) {
        return port32;
    }
    if (block->space != ACPI_SPACE_IO) {
        return 0;
    }
    return block->address != 0 ? (uint32_t)block->address : port32;
}

void fadtRead(struct Fadt *fadt, const uint8_t *bytes, size_t length) {
    uint8_t copy[FADT_SIZE] = {};
    if (length > FADT_SIZE) {
        logBiosWarning(
            "FADT (revision %u) is longer than ACPI 6.1 (FADT version 6) length, truncating length %zu to %zu",
            (unsigned)bytes[8], length, FADT_SIZE);
    }
    memcpy(copy, bytes, length < FADT_SIZE ? length : FADT_SIZE);
    *fadt = (struct Fadt){
        .revision = copy[8],
        .minorRevision = copy[MINOR_VERSION],
        .facs32 = load32(copy + FIRMWARE_CTRL),
        .xFacs = load64(copy + X_FIRMWARE_CTRL),
        .sciInterrupt = load16(copy + SCI_INT),
        .bootFlags = length <= FADT_V2_SIZE ? 0 : load16(copy + IAPC_BOOT_ARCH),
        .centuryRegister = copy[8] >= FADT_REVISION_X ? copy[CENTURY] : 0,
        .flags = load32(copy + FLAGS),
        .resetRegister = acpiAddressAt(copy + RESET_REG),
        .resetValue = copy[RESET_VALUE],
    };
    fadt->facs = fadt->facs32 != 0 ? fadt->facs32 : fadt->xFacs;
    fadt->dsdt = selectAddress("DSDT", load32(copy + DSDT), load64(copy + X_DSDT));
    // ACPICA converts no register block of a hardware-reduced FADT, as it has none.
    struct AcpiAddress timer =
        (fadt->flags & FADT_HW_REDUCED) != 0 ? acpiAddressAt(copy + X_PM_TMR_BLK) : convertPmTimer(copy);
    defaultPmTimerWidth(&timer);
    fadt->pmTimerPort = pmTimerPort(fadt->revision, &timer, load32(copy + PM_TMR_BLK));
}

void fadtLog(const struct Fadt *fadt) {
    if ((fadt->bootFlags & FADT_LEGACY_DEVICES) == 0) {
        logDebug("no legacy devices present");
    }
    if (fadt->revision >= FADT_REVISION_X && (fadt->bootFlags & FADT_8042) == 0) {
        logDebug("i8042 controller is absent");
    }
    if ((fadt->bootFlags & FADT_NO_CMOS_RTC) != 0) {
        logDebug("not registering RTC platform device");
    }
    if ((fadt->bootFlags & FADT_NO_VGA) != 0) {
        logDebug("probing for VGA not safe");
    }
    if (fadt->pmTimerPort != 0) {
        logInfo("PM-Timer IO Port: %#x", fadt->pmTimerPort);
    }
}

bool fadtAtLeast(const struct Fadt *fadt, uint8_t major, uint8_t minor) {
    return fadt->revision > major || (fadt->revision == major && fadt->minorRevision >= minor);
}
