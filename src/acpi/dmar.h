// ACPI's DMAR, Intel's VT-d table (VT-d spec 8.1): read now only for what the APIC needs, its x2APIC opt-out flag
// (docs/research/APIC.md); its remapping units come with the IOMMU. AMD's machines have an IVRS instead, with no
// such flag. Pure: the table's bytes in, so the tests build DMARs by hand.
#pragma once

#include <stddef.h>
#include <stdint.h>

// The flags byte: interrupt remapping supported, x2APIC opt-out, DMA control opt-in (Linux's DMAR_* in dmar.h).
static constexpr uint8_t DMAR_INTR_REMAP = 1u << 0;
static constexpr uint8_t DMAR_X2APIC_OPT_OUT = 1u << 1;

// The header, then the host address width less 1, the flags, ten reserved bytes.
static constexpr size_t DMAR_HEADER_SIZE = 48;

struct Dmar {
    // The bits a DMA address may have.
    unsigned hostAddressWidth;
    uint8_t flags;
};

// Reads the DMAR's length bytes, logging Linux's "DMAR: Host address width %d". 0; -EINVAL for one shorter than its
// header, or whose width is below a page's bits, as Linux's parse_dmar_table refuses it ("Invalid DMAR haw").
int dmarRead(struct Dmar *dmar, const uint8_t *bytes, size_t length);
