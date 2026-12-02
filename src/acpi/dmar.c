#include "acpi/dmar.h"

#include "lib/errno.h"
#define LOG_PREFIX "DMAR: "
#include "log/log.h"

static constexpr size_t WIDTH_OFFSET = 36;
static constexpr size_t FLAGS_OFFSET = 37;
// Linux's check, width < PAGE_SHIFT - 1: the stored width is one less than the bits.
static constexpr unsigned PAGE_BITS = 12;

int dmarRead(struct Dmar *dmar, const uint8_t *bytes, size_t length) {
    *dmar = (struct Dmar){0};
    if (length < DMAR_HEADER_SIZE) {
        logWarning("table of %zu bytes, shorter than its header", length);
        return -EINVAL;
    }
    if (bytes[WIDTH_OFFSET] < PAGE_BITS - 1) {
        logWarning("Invalid DMAR haw");
        return -EINVAL;
    }
    dmar->hostAddressWidth = bytes[WIDTH_OFFSET] + 1u;
    dmar->flags = bytes[FLAGS_OFFSET];
    logInfo("Host address width %u", dmar->hostAddressWidth);
    return 0;
}
