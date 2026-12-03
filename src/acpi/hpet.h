// ACPI's HPET table (IA-PC HPET 1.0a, 3.2.4): where the HPET's registers are, read by Linux's acpi_parse_hpet
// (docs/research/HPET.md). Pure: the table's bytes in, so the tests build tables by hand. The registers themselves:
// time/hpet.h.
#pragma once

#include <stddef.h>
#include <stdint.h>

// The header, the block's ID, the base address, the number, the minimum tick, the page protection.
static constexpr size_t HPET_TABLE_SIZE = 56;

// Some firmware writes the base shifted into the top half (Linux's comment: "even more broken BIOSes").
static constexpr uint64_t HPET_BOGUS_BASE = 0xfed0000000000000;

struct HpetTable {
    // The event timer block's ID: a copy of the capabilities register's low 32 bits.
    uint32_t id;
    // The registers' physical address.
    uint64_t base;
    // The HPET's number, its _UID in the namespace.
    uint8_t number;
    // The least comparator step in periodic mode.
    uint16_t minimumTick;
    // 0 no guarantee, 1 its 4 KiB page, 2 its 64 KiB hold nothing else; the high 4 bits the OEM's.
    uint8_t protection;
};

// Reads the table's length bytes as Linux: 0 and "HPET id: %#x base: %#lx"; -EINVAL, warned in Linux's words, for a
// table shorter than its fields, registers outside memory space, a base of 0, or the bogus base unless force (Linux's
// hpet=force), which then mends it to 0xfed00000.
int hpetTableRead(struct HpetTable *hpet, const uint8_t *bytes, size_t length, bool force);
