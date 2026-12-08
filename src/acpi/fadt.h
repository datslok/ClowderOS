// ACPI's FADT (5.2.9): the fixed hardware the firmware describes, read by Linux's rules (ACPICA's tbfadt.c, x86's
// acpi_parse_fadt) into our own struct and logged as Linux logs it (docs/architecture/acpi.md). Pure: the table's bytes
// in, so the tests build FADTs by hand. Only the length is trusted, never the revision ("the FADT revision value is
// unreliable", ACPICA): a short FADT reads as zeros past its end, as ACPICA copies it into a zeroed full-size one.
#pragma once

#include <stddef.h>
#include <stdint.h>

// IA-PC boot architecture flags (Table 5.10).
static constexpr uint16_t FADT_LEGACY_DEVICES = 1 << 0;
static constexpr uint16_t FADT_8042 = 1 << 1;
static constexpr uint16_t FADT_NO_VGA = 1 << 2;
static constexpr uint16_t FADT_NO_MSI = 1 << 3;
static constexpr uint16_t FADT_NO_ASPM = 1 << 4;
static constexpr uint16_t FADT_NO_CMOS_RTC = 1 << 5;

// Fixed feature flags (Table 5.9) the kernel reads.
static constexpr uint32_t FADT_32BIT_TIMER = 1 << 8;
static constexpr uint32_t FADT_RESET_REGISTER = 1 << 10;
static constexpr uint32_t FADT_APIC_CLUSTER = 1 << 18;
static constexpr uint32_t FADT_APIC_PHYSICAL = 1 << 19;
static constexpr uint32_t FADT_HW_REDUCED = 1 << 20;

// The generic address structure (5.2.3.2) and the address spaces the kernel reaches.
struct AcpiAddress {
    uint8_t space;
    uint8_t bitWidth;
    uint8_t bitOffset;
    uint8_t accessSize;
    uint64_t address;
};
static constexpr uint8_t ACPI_SPACE_MEMORY = 0;
static constexpr uint8_t ACPI_SPACE_IO = 1;
static constexpr size_t ACPI_ADDRESS_SIZE = 12;

// The generic address structure at bytes, as a table lays it out.
struct AcpiAddress acpiAddressAt(const uint8_t *bytes);

struct Fadt {
    uint8_t revision;
    // From ACPI 5.1; 0 in a FADT too short to hold it.
    uint8_t minorRevision;
    // The 64-bit address when not 0, ACPICA's acpi_tb_select_address.
    uint64_t dsdt;
    // Both FACS addresses as written, as Linux lists each; facs is the one used, the 32-bit one first, as ACPICA's
    // acpi_gbl_use32_bit_facs_addresses (machines failed to resume from the 64-bit one: kernel.org bug 74021).
    uint32_t facs32;
    uint64_t xFacs;
    uint64_t facs;
    uint16_t sciInterrupt;
    // 0 in a FADT of ACPI 2.0's length or shorter, as ACPICA clears ACPI 1.0's reserved bytes.
    uint16_t bootFlags;
    // The battery clock's register holding the century, 0 for none; from revision 3, as Linux.
    uint8_t centuryRegister;
    uint32_t flags;
    // The PM timer's I/O port by x86 Linux's rule, 0 for none.
    uint32_t pmTimerPort;
    struct AcpiAddress resetRegister;
    uint8_t resetValue;
};

// Reads the FADT's length bytes, warning as ACPICA of a FADT longer than it knows and of 32-bit and 64-bit fields that
// disagree (the 64-bit one wins). Never fails: any length reads, the missing fields as zero.
void fadtRead(struct Fadt *fadt, const uint8_t *bytes, size_t length);

// x86 Linux's acpi_parse_fadt lines: the legacy hardware missing, at the debug level, then the PM timer's port.
void fadtLog(const struct Fadt *fadt);

// The FADT says ACPI major.minor or later.
bool fadtAtLeast(const struct Fadt *fadt, uint8_t major, uint8_t minor);
