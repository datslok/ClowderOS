// ACPI's tables (docs/research/ACPI.md): the RSDP the loader gives, the root table it names, and each table's header,
// read as untrusted input by our own code and logged as Linux logs them. Firmware memory is reached through the
// caller's map and unmap, so the Windows tests hand it fake memory; the kernel maps it read-only and write-back, as
// Linux maps it. Headers are read once at boot; a table is mapped whole, and its checksum checked, only when used, so
// the cost grows with the tables read, not with those the firmware lists.
#pragma once

#include <stddef.h>
#include <stdint.h>

// ACPI 6.5's sizes: every table's header (5.2.6); the RSDP of ACPI 1.0 and from revision 2 on (5.2.5.3).
static constexpr size_t ACPI_HEADER_SIZE = 36;
static constexpr size_t ACPI_RSDP_V1_SIZE = 20;
static constexpr size_t ACPI_RSDP_SIZE = 36;

// A roof on a table's length, so a garbage length cannot map gigabytes: 16 times the largest DSDT we know of, about
// 1 MiB on servers [unverified]. No real table comes near it.
static constexpr uint32_t ACPI_TABLE_SIZE_MOST = 16 * 1024 * 1024;

// The header as the firmware lays it out, every field at its offset with no padding; copied out, never cast onto the
// firmware's bytes.
struct AcpiHeader {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oemId[6];
    char oemTableId[8];
    uint32_t oemRevision;
    char creatorId[4];
    uint32_t creatorRevision;
};
static_assert(sizeof(struct AcpiHeader) == ACPI_HEADER_SIZE);

// How firmware memory is reached and the list's memory had.
struct AcpiMemory {
    // Maps size bytes at physical for reading: 0 and their address, or a negative error code.
    int (*map)(void *context, uint64_t physical, size_t size, const void **address);
    void (*unmap)(void *context, const void *address);
    void *(*allocate)(void *context, size_t size);
    void (*free)(void *context, void *block);
    void *context;
};

struct AcpiTable {
    uint64_t physical;
    struct AcpiHeader header;
    // Its checksum was checked (and warned of, if bad) at its first map.
    bool checked;
};

struct AcpiTables {
    struct AcpiMemory memory;
    uint8_t rsdpRevision;
    bool usesXsdt;
    // The tables the root table names, in its order, those refused left out.
    struct AcpiTable *list;
    size_t count;
};

// Reads the RSDP at rsdpPhysical, the root table it names (the XSDT; the RSDT for an RSDP before revision 2, without an
// XSDT, when useRsdt asks, as Linux's acpi=rsdt, or when the XSDT is refused) and each listed table's header, logging
// each as Linux. A null entry is skipped; a table that cannot be mapped or whose length is shorter than its header or
// past the roof is dropped with a warning. 0; -ENODEV for no RSDP; -EINVAL for an RSDP or root table refused, logged;
// -ENOMEM. tables is set whatever the outcome, so acpiTablesFree can always follow.
int acpiTablesRead(struct AcpiTables *tables, const struct AcpiMemory *memory, uint64_t rsdpPhysical, bool useRsdt);

void acpiTablesFree(struct AcpiTables *tables);

// The instance-th table (from 0) with this 4-letter signature, as Linux's acpi_get_table: nullptr if there is none.
struct AcpiTable *acpiTableFind(const struct AcpiTables *tables, const char *signature, unsigned instance);

// Maps the whole table for reading, checking its checksum at the first map: a bad one warns, as Linux, FreeBSD and
// uACPI warn, and the table is used. 0 and its bytes, or the map's error.
int acpiTableMap(const struct AcpiTables *tables, struct AcpiTable *table, const void **bytes);
void acpiTableUnmap(const struct AcpiTables *tables, const void *bytes);
