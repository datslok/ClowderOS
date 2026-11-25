// Limine's hand-over (external/limine-protocol/PROTOCOL.md): the kernel leaves requests in its image, between a
// start and an end marker, and Limine fills in each one's response before jumping in. The only file including
// Limine's header.
#include "boot/boot.h"

#include <limine.h>

// Base revision 6, the newest: Limine sets the tag's last value to 0 when it complies. Revisions 0 to 5 are
// deprecated.
[[gnu::used, gnu::section(".limine_requests")]]
static volatile uint64_t baseRevision[] = LIMINE_BASE_REVISION(6);

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_executable_cmdline_request commandLineRequest = {
    .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST_ID,
    .revision = 0,
};

[[gnu::used, gnu::section(".limine_requests_start")]]
static volatile uint64_t requestsStart[] = LIMINE_REQUESTS_START_MARKER;

[[gnu::used, gnu::section(".limine_requests_end")]]
static volatile uint64_t requestsEnd[] = LIMINE_REQUESTS_END_MARKER;

bool bootRevisionSupported(void) {
    return LIMINE_BASE_REVISION_SUPPORTED(baseRevision);
}

const char *bootCommandLine(void) {
    struct limine_executable_cmdline_response *response = commandLineRequest.response;
    return response == nullptr ? nullptr : response->cmdline;
}
