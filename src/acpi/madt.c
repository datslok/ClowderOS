// The MADT read as Linux reads it (docs/architecture/acpi.md): the whole table walked and checked first, then one pass
// a kind of entry, in Linux's order, so the log matches Linux's line for line.
#define LOG_PREFIX "ACPI: "

#include "acpi/madt.h"

#include "lib/errno.h"
#include "lib/format.h"
#include "lib/memory.h"
#include "log/log.h"

// The MADT's header (Table 5.19): the common header, the local APIC address, the flags; entries from byte 44.
static constexpr size_t MADT_HEADER_SIZE = 44;
static constexpr size_t MADT_LOCAL_APIC_ADDRESS = 36;
static constexpr size_t MADT_FLAGS = 40;
static constexpr uint32_t MADT_PCAT_COMPAT = 1;

enum MadtType : uint8_t {
    TYPE_LOCAL_APIC = 0,
    TYPE_IO_APIC = 1,
    TYPE_OVERRIDE = 2,
    TYPE_NMI_SOURCE = 3,
    TYPE_LOCAL_APIC_NMI = 4,
    TYPE_ADDRESS_OVERRIDE = 5,
    TYPE_X2APIC = 9,
    TYPE_X2APIC_NMI = 0xa,
};

// The local APIC flags (Table 5.23).
static constexpr uint32_t CPU_ENABLED = 1;
static constexpr uint32_t CPU_ONLINE_CAPABLE = 2;
static constexpr uint8_t LOCAL_APIC_ID_INVALID = 0xff;
static constexpr uint32_t X2APIC_ID_INVALID = 0xffffffff;
static constexpr uint8_t LOCAL_APIC_NMI_ALL_CPUS = 0xff;
// The pin the spec wires NMI to; Linux warns of any other.
static constexpr uint8_t NMI_LINT = 1;

// Each used type's structure, its fields' offsets in the entry; an entry shorter is refused, Linux's BAD_MADT_ENTRY.
static size_t structureSize(uint8_t type) {
    switch (type) {
    case TYPE_LOCAL_APIC:
    case TYPE_NMI_SOURCE:
        return 8;
    case TYPE_IO_APIC:
    case TYPE_ADDRESS_OVERRIDE:
    case TYPE_X2APIC_NMI:
        return 12;
    case TYPE_OVERRIDE:
        return 10;
    case TYPE_LOCAL_APIC_NMI:
        return 6;
    case TYPE_X2APIC:
        return 16;
    default:
        return 0;
    }
}

static uint16_t read16(const uint8_t *bytes) {
    uint16_t value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static uint32_t read32(const uint8_t *bytes) {
    uint32_t value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static uint64_t read64(const uint8_t *bytes) {
    uint64_t value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

// Linux's mps_inti_flags_polarity and mps_inti_flags_trigger.
static const char *const POLARITY[] = {"dfl", "high", "res", "low"};
static const char *const TRIGGER[] = {"dfl", "edge", "res", "level"};

static const char *polarity(uint16_t flags) {
    return POLARITY[flags & MADT_POLARITY_MASK];
}

static const char *trigger(uint16_t flags) {
    return TRIGGER[(flags & MADT_TRIGGER_MASK) >> 2];
}

// Every entry's length checked, counting each type: nullptr, or what is wrong, written into reason.
static const char *checkEntries(const uint8_t *bytes, size_t length, size_t counts[256], char *reason, size_t size) {
    for (size_t offset = MADT_HEADER_SIZE; offset < length;) {
        if (length - offset < 2 || bytes[offset + 1] > length - offset) {
            formatText(reason, size, "an entry running past the table's end at offset %zu", offset);
            return reason;
        }
        uint8_t type = bytes[offset];
        uint8_t entryLength = bytes[offset + 1];
        // A length under 2 never moves the walk on: other kernels loop forever on it.
        if (entryLength < 2) {
            formatText(reason, size, "an entry of length %u at offset %zu", (unsigned)entryLength, offset);
            return reason;
        }
        if (entryLength < structureSize(type)) {
            formatText(reason, size, "a type %u entry of length %u, shorter than its %zu bytes, at offset %zu",
                       (unsigned)type, (unsigned)entryLength, structureSize(type), offset);
            return reason;
        }
        counts[type]++;
        offset += entryLength;
    }
    return nullptr;
}

// The next entry of either type from *offset on, or nullptr; the walk was checked whole first.
static const uint8_t *nextOf(const uint8_t *bytes, size_t length, size_t *offset, uint8_t type, uint8_t otherType) {
    while (*offset < length) {
        const uint8_t *entry = bytes + *offset;
        *offset += entry[1];
        if (entry[0] == type || entry[0] == otherType) {
            return entry;
        }
    }
    return nullptr;
}

// Linux's acpi_is_processor_usable.
static bool usable(uint32_t flags, const struct MadtRules *rules) {
    if ((flags & CPU_ENABLED) != 0) {
        return true;
    }
    if (rules->onlineCapable) {
        return (flags & CPU_ONLINE_CAPABLE) != 0;
    }
    return rules->hypervisor;
}

// Linux's has_lapic_cpus: a usable local APIC entry with a valid ID.
static bool hasLocalApicCpus(const uint8_t *bytes, size_t length, const struct MadtRules *rules) {
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry; (entry = nextOf(bytes, length, &offset, TYPE_LOCAL_APIC, TYPE_LOCAL_APIC)) != nullptr;) {
        if (entry[3] != LOCAL_APIC_ID_INVALID && usable(read32(entry + 4), rules)) {
            return true;
        }
    }
    return false;
}

// Linux's topology_register_apic, an APIC ID once: a repeat makes it present if it says so. A search a CPU, so n^2 at
// boot for n CPUs: 8 million steps for 4,096, well under a millisecond.
static void addCpu(struct Madt *madt, uint32_t apicId, uint32_t acpiId, bool enabled) {
    for (size_t index = 0; index < madt->cpuCount; index++) {
        struct MadtCpu *cpu = &madt->cpus[index];
        if (cpu->apicId == apicId) {
            madt->enabledCount += enabled && !cpu->enabled;
            cpu->enabled = cpu->enabled || enabled;
            return;
        }
    }
    madt->cpus[madt->cpuCount++] = (struct MadtCpu){.apicId = apicId, .acpiId = acpiId, .enabled = enabled};
    madt->enabledCount += enabled;
}

// Linux's acpi_parse_lapic and acpi_parse_x2apic, in one pass in the MADT's order.
static void readCpus(struct Madt *madt, const uint8_t *bytes, size_t length, const struct MadtRules *rules) {
    bool localApicCpus = hasLocalApicCpus(bytes, length, rules);
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry; (entry = nextOf(bytes, length, &offset, TYPE_LOCAL_APIC, TYPE_X2APIC)) != nullptr;) {
        if (entry[0] == TYPE_LOCAL_APIC) {
            uint32_t flags = read32(entry + 4);
            logDebug("LAPIC (acpi_id[0x%02x] lapic_id[0x%02x] %s)", entry[2], entry[3],
                     (flags & CPU_ENABLED) != 0 ? "enabled" : "disabled");
            if (entry[3] != LOCAL_APIC_ID_INVALID && usable(flags, rules)) {
                addCpu(madt, entry[3], entry[2], (flags & CPU_ENABLED) != 0);
            }
            continue;
        }
        uint32_t apicId = read32(entry + 4);
        uint32_t flags = read32(entry + 8);
        uint32_t uid = read32(entry + 12);
        logDebug("X2APIC (apic_id[0x%02x] uid[0x%02x] %s)", apicId, uid,
                 (flags & CPU_ENABLED) != 0 ? "enabled" : "disabled");
        // The spec: with valid local APIC entries, x2APIC entries hold only IDs from 0xff on.
        if (apicId != X2APIC_ID_INVALID && usable(flags, rules) && !(localApicCpus && apicId < LOCAL_APIC_ID_INVALID)) {
            addCpu(madt, apicId, uid, (flags & CPU_ENABLED) != 0);
        }
    }
}

static void addLocalNmi(struct Madt *madt, uint32_t acpiId, uint16_t flags, uint8_t lint) {
    if (lint != NMI_LINT) {
        logWarning("NMI not connected to LINT 1!");
    }
    madt->localNmis[madt->localNmiCount++] = (struct MadtLocalNmi){.acpiId = acpiId, .flags = flags, .lint = lint};
}

// Linux's passes: the x2APIC NMIs, then the local APIC ones.
static void readLocalNmis(struct Madt *madt, const uint8_t *bytes, size_t length) {
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry; (entry = nextOf(bytes, length, &offset, TYPE_X2APIC_NMI, TYPE_X2APIC_NMI)) != nullptr;) {
        uint16_t flags = read16(entry + 2);
        uint32_t uid = read32(entry + 4);
        logInfo("X2APIC_NMI (uid[0x%02x] %s %s lint[0x%x])", uid, polarity(flags), trigger(flags), entry[8]);
        addLocalNmi(madt, uid, flags, entry[8]);
    }
    offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry;
         (entry = nextOf(bytes, length, &offset, TYPE_LOCAL_APIC_NMI, TYPE_LOCAL_APIC_NMI)) != nullptr;) {
        uint16_t flags = read16(entry + 3);
        logInfo("LAPIC_NMI (acpi_id[0x%02x] %s %s lint[0x%x])", entry[2], polarity(flags), trigger(flags), entry[5]);
        addLocalNmi(madt, entry[2] == LOCAL_APIC_NMI_ALL_CPUS ? MADT_ALL_CPUS : entry[2], flags, entry[5]);
    }
}

static void readIoApics(struct Madt *madt, const uint8_t *bytes, size_t length) {
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry; (entry = nextOf(bytes, length, &offset, TYPE_IO_APIC, TYPE_IO_APIC)) != nullptr;) {
        struct MadtIoApic ioApic = {.id = entry[2], .address = read32(entry + 4), .gsiBase = read32(entry + 8)};
        logDebug("IOAPIC (id[0x%02x] address[0x%08x] gsi_base[%u])", ioApic.id, ioApic.address, ioApic.gsiBase);
        madt->ioApics[madt->ioApicCount++] = ioApic;
    }
}

static void readOverrides(struct Madt *madt, const uint8_t *bytes, size_t length) {
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry; (entry = nextOf(bytes, length, &offset, TYPE_OVERRIDE, TYPE_OVERRIDE)) != nullptr;) {
        struct MadtOverride override = {
            .bus = entry[2], .sourceIrq = entry[3], .gsi = read32(entry + 4), .flags = read16(entry + 8)};
        logInfo("INT_SRC_OVR (bus %u bus_irq %u global_irq %u %s %s)", override.bus, override.sourceIrq, override.gsi,
                polarity(override.flags), trigger(override.flags));
        uint16_t reserved = override.flags & ~(MADT_POLARITY_MASK | MADT_TRIGGER_MASK);
        if (reserved != 0) {
            logInfo("INT_SRC_OVR unexpected reserved flags: 0x%x", reserved);
        }
        madt->overrides[madt->overrideCount++] = override;
    }
}

static void readNmiSources(struct Madt *madt, const uint8_t *bytes, size_t length) {
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry; (entry = nextOf(bytes, length, &offset, TYPE_NMI_SOURCE, TYPE_NMI_SOURCE)) != nullptr;) {
        struct MadtNmiSource source = {.flags = read16(entry + 2), .gsi = read32(entry + 4)};
        logInfo("NMI_SRC (%s %s global_irq %u)", polarity(source.flags), trigger(source.flags), source.gsi);
        madt->nmiSources[madt->nmiSourceCount++] = source;
    }
}

// Each list's room in one block, sized by the counts; every structure is 4-aligned and a multiple of 4.
static int allocateLists(struct Madt *madt, const size_t counts[256], const struct AcpiMemory *memory) {
    size_t cpus = counts[TYPE_LOCAL_APIC] + counts[TYPE_X2APIC];
    size_t localNmis = counts[TYPE_LOCAL_APIC_NMI] + counts[TYPE_X2APIC_NMI];
    size_t size = cpus * sizeof(struct MadtCpu) + counts[TYPE_IO_APIC] * sizeof(struct MadtIoApic) +
                  counts[TYPE_OVERRIDE] * sizeof(struct MadtOverride) +
                  counts[TYPE_NMI_SOURCE] * sizeof(struct MadtNmiSource) + localNmis * sizeof(struct MadtLocalNmi);
    static_assert(alignof(struct MadtCpu) <= 4 && sizeof(struct MadtNmiSource) % 4 == 0);
    if (size == 0) {
        return 0;
    }
    uint8_t *block = memory->allocate(memory->context, size);
    if (block == nullptr) {
        return -ENOMEM;
    }
    madt->block = block;
    madt->cpus = (struct MadtCpu *)block;
    madt->ioApics = (struct MadtIoApic *)(madt->cpus + cpus);
    madt->overrides = (struct MadtOverride *)(madt->ioApics + counts[TYPE_IO_APIC]);
    madt->nmiSources = (struct MadtNmiSource *)(madt->overrides + counts[TYPE_OVERRIDE]);
    madt->localNmis = (struct MadtLocalNmi *)(madt->nmiSources + counts[TYPE_NMI_SOURCE]);
    return 0;
}

int madtRead(struct Madt *madt, const uint8_t *bytes, size_t length, const struct MadtRules *rules,
             const struct AcpiMemory *memory) {
    *madt = (struct Madt){};
    char reason[96];
    if (length < MADT_HEADER_SIZE) {
        logWarning("MADT refused: length %zu, shorter than its header", length);
        return -EINVAL;
    }
    size_t counts[256] = {};
    const char *problem = checkEntries(bytes, length, counts, reason, sizeof reason);
    if (problem != nullptr) {
        logWarning("MADT refused: %s", problem);
        return -EINVAL;
    }
    int error = allocateLists(madt, counts, memory);
    if (error != 0) {
        return error;
    }
    uint32_t address = read32(bytes + MADT_LOCAL_APIC_ADDRESS);
    madt->localApicAddress = address;
    madt->pcatCompat = (read32(bytes + MADT_FLAGS) & MADT_PCAT_COMPAT) != 0;
    logDebug("Local APIC address 0x%08x", address);
    size_t offset = MADT_HEADER_SIZE;
    for (const uint8_t *entry;
         (entry = nextOf(bytes, length, &offset, TYPE_ADDRESS_OVERRIDE, TYPE_ADDRESS_OVERRIDE)) != nullptr;) {
        madt->localApicAddress = read64(entry + 4);
        logInfo("LAPIC_ADDR_OVR (address[0x%llx])", (unsigned long long)madt->localApicAddress);
    }
    readCpus(madt, bytes, length, rules);
    readLocalNmis(madt, bytes, length);
    readIoApics(madt, bytes, length);
    readOverrides(madt, bytes, length);
    readNmiSources(madt, bytes, length);
    logInfo("Using ACPI %s configuration information",
            madt->ioApicCount > 0 ? "(MADT) for SMP" : "for processor (LAPIC)");
    logWrite(LOG_INFO, "CPU topo: Allowing %zu present CPUs plus %zu hotplug CPUs", madt->enabledCount,
             madt->cpuCount - madt->enabledCount);
    return 0;
}

void madtFree(struct Madt *madt, const struct AcpiMemory *memory) {
    if (madt->block != nullptr) {
        memory->free(memory->context, madt->block);
    }
    *madt = (struct Madt){};
}
