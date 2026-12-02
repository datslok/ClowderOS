// ACPI's tables read as Linux reads them (docs/architecture/acpi.md): every length and offset checked, as the
// firmware's bytes are untrusted input; a checksum only warns, as Linux, FreeBSD and uACPI warn.
#define LOG_PREFIX "ACPI: "

#include "acpi/tables.h"

#include "lib/errno.h"
#include "lib/format.h"
#include "lib/memory.h"
#include "log/log.h"

// The RSDP's fields (5.2.5.3) and the root tables' entry sizes (5.2.7, 5.2.8).
static constexpr size_t RSDP_OEM_ID = 9;
static constexpr size_t RSDP_REVISION = 15;
static constexpr size_t RSDP_RSDT = 16;
static constexpr size_t RSDP_LENGTH = 20;
static constexpr size_t RSDP_XSDT = 24;
static constexpr size_t RSDT_ENTRY_SIZE = 4;
static constexpr size_t XSDT_ENTRY_SIZE = 8;
// From revision 2 the RSDP has a length, the XSDT and the extended checksum (ACPICA: revision > 1).
static constexpr uint8_t RSDP_REVISION_XSDT = 2;

static uint8_t sumOf(const uint8_t *bytes, size_t length) {
    uint8_t sum = 0;
    for (size_t index = 0; index < length; index++) {
        sum = (uint8_t)(sum + bytes[index]);
    }
    return sum;
}

// ACPICA's acpi_tb_fix_string: a character that does not print shows as '?'; a 0 ends the field.
static void printable(char *out, const char *field, size_t length) {
    size_t index = 0;
    for (; index < length && field[index] != '\0'; index++) {
        unsigned char character = (unsigned char)field[index];
        out[index] = character >= 0x20 && character < 0x7f ? (char)character : '?';
    }
    out[index] = '\0';
}

// A table's signature as its lines show it.
struct Signature {
    char text[5];
};

static struct Signature signatureOf(const struct AcpiHeader *header) {
    struct Signature signature;
    printable(signature.text, header->signature, sizeof(header->signature));
    return signature;
}

static bool isFacs(const struct AcpiHeader *header) {
    return memcmp(header->signature, "FACS", 4) == 0;
}

// acpi_tb_print_table_header's line for a table: the FACS has only a signature and a length.
static void logHeader(uint64_t physical, const struct AcpiHeader *header) {
    if (isFacs(header)) {
        logInfo("%-4.4s 0x%016llX %06X", signatureOf(header).text, (unsigned long long)physical, header->length);
        return;
    }
    char oemId[7];
    char oemTableId[9];
    char creatorId[5];
    printable(oemId, header->oemId, sizeof(header->oemId));
    printable(oemTableId, header->oemTableId, sizeof(header->oemTableId));
    printable(creatorId, header->creatorId, sizeof(header->creatorId));
    logInfo("%-4.4s 0x%016llX %06X (v%02u %-6.6s %-8.8s %08X %-4.4s %08X)", signatureOf(header).text,
            (unsigned long long)physical, header->length, (unsigned)header->revision, oemId, oemTableId,
            header->oemRevision, creatorId, header->creatorRevision);
}

// ACPICA's acpi_ut_verify_checksum: a bad sum is a BIOS warning naming the byte the table should hold.
static void checkChecksum(const struct AcpiHeader *header, const uint8_t *bytes) {
    uint8_t sum = sumOf(bytes, header->length);
    if (sum != 0) {
        logBiosWarning("Incorrect checksum in table [%s] - 0x%02X, should be 0x%02X", signatureOf(header).text,
                       (unsigned)header->checksum, (unsigned)(uint8_t)(header->checksum - sum));
    }
}

// The header at physical, copied out: 0, or the map's error.
static int readHeader(const struct AcpiMemory *memory, uint64_t physical, struct AcpiHeader *header) {
    const void *bytes = nullptr;
    int error = memory->map(memory->context, physical, ACPI_HEADER_SIZE, &bytes);
    if (error != 0) {
        return error;
    }
    memcpy(header, bytes, ACPI_HEADER_SIZE);
    memory->unmap(memory->context, bytes);
    return 0;
}

// What is wrong with a table's length for a table at all, or nullptr; the reason written into reason.
static const char *lengthProblem(const struct AcpiHeader *header, size_t least, char *reason, size_t size) {
    if (header->length > ACPI_TABLE_SIZE_MOST) {
        formatText(reason, size, "length %u, past the roof of %u", header->length, ACPI_TABLE_SIZE_MOST);
        return reason;
    }
    if (header->length < least) {
        formatText(reason, size, "length %u, %s", header->length,
                   least == ACPI_HEADER_SIZE ? "shorter than its header" : "no room for an entry");
        return reason;
    }
    return nullptr;
}

struct Rsdp {
    uint8_t revision;
    uint64_t rsdt;
    uint64_t xsdt;
};

// The RSDP checked as ACPICA's acpi_tb_validate_rsdp, then logged: 0, or -EINVAL with the reason logged.
static int readRsdp(const struct AcpiMemory *memory, uint64_t physical, struct Rsdp *rsdp) {
    uint8_t bytes[ACPI_RSDP_SIZE];
    const void *mapped = nullptr;
    int error = memory->map(memory->context, physical, sizeof bytes, &mapped);
    if (error != 0) {
        logWarning("RSDP at %#llx refused: not mapped (error %d)", (unsigned long long)physical, error);
        return -EINVAL;
    }
    memcpy(bytes, mapped, sizeof bytes);
    memory->unmap(memory->context, mapped);
    const char *problem = nullptr;
    rsdp->revision = bytes[RSDP_REVISION];
    if (memcmp(bytes, "RSD PTR ", 8) != 0) {
        problem = "no \"RSD PTR \" signature";
    } else if (sumOf(bytes, ACPI_RSDP_V1_SIZE) != 0) {
        problem = "bad checksum";
    } else if (rsdp->revision >= RSDP_REVISION_XSDT && sumOf(bytes, ACPI_RSDP_SIZE) != 0) {
        problem = "bad extended checksum";
    }
    if (problem != nullptr) {
        logWarning("RSDP at %#llx refused: %s", (unsigned long long)physical, problem);
        return -EINVAL;
    }
    uint32_t rsdt = 0;
    uint32_t length = ACPI_RSDP_V1_SIZE;
    rsdp->xsdt = 0;
    memcpy(&rsdt, bytes + RSDP_RSDT, sizeof rsdt);
    rsdp->rsdt = rsdt;
    if (rsdp->revision >= RSDP_REVISION_XSDT) {
        memcpy(&length, bytes + RSDP_LENGTH, sizeof length);
        memcpy(&rsdp->xsdt, bytes + RSDP_XSDT, sizeof rsdp->xsdt);
    }
    char oemId[7];
    printable(oemId, (const char *)bytes + RSDP_OEM_ID, 6);
    logInfo("RSDP 0x%016llX %06X (v%02u %-6.6s)", (unsigned long long)physical, length, (unsigned)rsdp->revision,
            oemId);
    return 0;
}

// The root table at physical, mapped whole and checked: 0 and its header and bytes, or the reason it is refused.
static const char *mapRoot(const struct AcpiMemory *memory, uint64_t physical, const char *signature, size_t entrySize,
                           struct AcpiHeader *header, const uint8_t **bytes, char *reason, size_t size) {
    int error = readHeader(memory, physical, header);
    if (error != 0) {
        formatText(reason, size, "not mapped (error %d)", error);
        return reason;
    }
    if (memcmp(header->signature, signature, 4) != 0) {
        formatText(reason, size, "not an %s", signature);
        return reason;
    }
    const char *problem = lengthProblem(header, ACPI_HEADER_SIZE + entrySize, reason, size);
    if (problem != nullptr) {
        return problem;
    }
    error = memory->map(memory->context, physical, header->length, (const void **)bytes);
    if (error != 0) {
        formatText(reason, size, "not mapped (error %d)", error);
        return reason;
    }
    return nullptr;
}

// The table at physical: its header checked, kept and logged, and its place in the list; or nullptr, dropped with a
// warning.
static struct AcpiTable *addTable(struct AcpiTables *tables, uint64_t physical) {
    struct AcpiHeader header;
    int error = readHeader(&tables->memory, physical, &header);
    if (error != 0) {
        logWarning("table at %#llx dropped: not mapped (error %d)", (unsigned long long)physical, error);
        return nullptr;
    }
    char reason[64];
    const char *problem = lengthProblem(&header, ACPI_HEADER_SIZE, reason, sizeof reason);
    if (problem != nullptr) {
        logWarning("[%s] at %#llx dropped: %s", signatureOf(&header).text, (unsigned long long)physical, problem);
        return nullptr;
    }
    logHeader(physical, &header);
    struct AcpiTable *table = &tables->list[tables->count++];
    *table = (struct AcpiTable){.physical = physical, .header = header};
    return table;
}

// The tables the FADT names, listed after it: the DSDT and both FACS addresses.
static constexpr size_t FADT_TABLES = 3;

// ACPICA's acpi_tb_parse_fadt for the first FADT: read, then the DSDT and each FACS address listed after it. Linux
// lists both FACS addresses when both are set, even when equal, as its check for duplicates is off at boot
// (acpi_verify_table_checksum). A later FADT is listed but not read, as no machine has two [inf].
static void readFadt(struct AcpiTables *tables, struct AcpiTable *table) {
    const uint8_t *bytes = nullptr;
    int error = acpiTableMap(tables, table, (const void **)&bytes);
    if (error != 0) {
        logWarning("FADT not mapped (error %d)", error);
        return;
    }
    fadtRead(&tables->fadt, bytes, table->header.length);
    acpiTableUnmap(tables, bytes);
    tables->haveFadt = true;
    const uint64_t named[FADT_TABLES] = {tables->fadt.dsdt, tables->fadt.facs32, tables->fadt.xFacs};
    for (size_t index = 0; index < FADT_TABLES; index++) {
        if (named[index] != 0) {
            addTable(tables, named[index]);
        }
    }
}

// The root table's entries, each table's header read; root mapped whole by mapRoot.
static int readEntries(struct AcpiTables *tables, const struct AcpiHeader *root, const uint8_t *bytes,
                       size_t entrySize) {
    size_t entries = (root->length - ACPI_HEADER_SIZE) / entrySize;
    tables->list = tables->memory.allocate(tables->memory.context, (entries + FADT_TABLES) * sizeof(struct AcpiTable));
    if (tables->list == nullptr) {
        return -ENOMEM;
    }
    for (size_t index = 0; index < entries; index++) {
        // XSDT entries are only 4-aligned: copied, never read in place.
        uint64_t physical = 0;
        memcpy(&physical, bytes + ACPI_HEADER_SIZE + index * entrySize, entrySize);
        if (physical == 0) {
            continue;
        }
        struct AcpiTable *added = addTable(tables, physical);
        if (added != nullptr && !tables->haveFadt && memcmp(added->header.signature, "FACP", 4) == 0) {
            readFadt(tables, added);
        }
    }
    return 0;
}

// The root table logged, its checksum checked and its entries read, then unmapped: 0 or -ENOMEM.
static int finishRoot(struct AcpiTables *tables, uint64_t physical, const struct AcpiHeader *root, const uint8_t *bytes,
                      size_t entrySize) {
    logHeader(physical, root);
    checkChecksum(root, bytes);
    int error = readEntries(tables, root, bytes, entrySize);
    tables->memory.unmap(tables->memory.context, bytes);
    return error;
}

int acpiTablesRead(struct AcpiTables *tables, const struct AcpiMemory *memory, uint64_t rsdpPhysical, bool useRsdt) {
    *tables = (struct AcpiTables){.memory = *memory};
    if (rsdpPhysical == 0) {
        return -ENODEV;
    }
    struct Rsdp rsdp;
    int error = readRsdp(memory, rsdpPhysical, &rsdp);
    if (error != 0) {
        return error;
    }
    tables->rsdpRevision = rsdp.revision;
    tables->usesXsdt = rsdp.revision >= RSDP_REVISION_XSDT && rsdp.xsdt != 0 && !useRsdt;
    struct AcpiHeader root;
    const uint8_t *bytes = nullptr;
    char reason[64];
    if (tables->usesXsdt) {
        const char *problem = mapRoot(memory, rsdp.xsdt, "XSDT", XSDT_ENTRY_SIZE, &root, &bytes, reason, sizeof reason);
        if (problem == nullptr) {
            return finishRoot(tables, rsdp.xsdt, &root, bytes, XSDT_ENTRY_SIZE);
        }
        logWarning("XSDT at %#llx refused: %s%s", (unsigned long long)rsdp.xsdt, problem,
                   rsdp.rsdt != 0 ? "; using the RSDT" : "");
        tables->usesXsdt = false;
    }
    if (rsdp.rsdt == 0) {
        return -EINVAL;
    }
    const char *problem = mapRoot(memory, rsdp.rsdt, "RSDT", RSDT_ENTRY_SIZE, &root, &bytes, reason, sizeof reason);
    if (problem != nullptr) {
        logWarning("RSDT at %#llx refused: %s", (unsigned long long)rsdp.rsdt, problem);
        return -EINVAL;
    }
    return finishRoot(tables, rsdp.rsdt, &root, bytes, RSDT_ENTRY_SIZE);
}

void acpiTablesFree(struct AcpiTables *tables) {
    if (tables->list != nullptr) {
        tables->memory.free(tables->memory.context, tables->list);
    }
    tables->list = nullptr;
    tables->count = 0;
}

struct AcpiTable *acpiTableFind(const struct AcpiTables *tables, const char *signature, unsigned instance) {
    for (size_t index = 0; index < tables->count; index++) {
        if (memcmp(tables->list[index].header.signature, signature, 4) == 0 && instance-- == 0) {
            return &tables->list[index];
        }
    }
    return nullptr;
}

int acpiTableMap(const struct AcpiTables *tables, struct AcpiTable *table, const void **bytes) {
    int error = tables->memory.map(tables->memory.context, table->physical, table->header.length, bytes);
    if (error != 0) {
        return error;
    }
    if (!table->checked && !isFacs(&table->header)) {
        checkChecksum(&table->header, *bytes);
        table->checked = true;
    }
    return 0;
}

void acpiTableUnmap(const struct AcpiTables *tables, const void *bytes) {
    tables->memory.unmap(tables->memory.context, bytes);
}
