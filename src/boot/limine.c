// Limine's hand-over (external/limine-protocol/PROTOCOL.md): the kernel leaves requests in its image, between a
// start and an end marker, and Limine fills in each one's response before jumping in. The copy into our own boot
// information is limine_copy.c's, tested on Windows; this file only holds the requests a real Limine answers.
#include "boot/boot.h"
#include "boot/limine_copy.h"

// Base revision 6, the newest: Limine sets the tag's last value to 0 when it complies. Revisions 0 to 5 are
// deprecated.
[[gnu::used, gnu::section(".limine_requests")]]
static volatile uint64_t baseRevision[] = LIMINE_BASE_REVISION(6);

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_memmap_request memoryMapRequest = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_hhdm_request directMapRequest = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0,
};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_executable_address_request kernelAddressRequest = {
    .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID,
    .revision = 0,
};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_framebuffer_request framebufferRequest = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0,
};

[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_executable_cmdline_request commandLineRequest = {
    .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST_ID,
    .revision = 0,
};

// The kernel's own file, for its symbol table: names in a panic's call stack.
[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_executable_file_request kernelFileRequest = {
    .id = LIMINE_EXECUTABLE_FILE_REQUEST_ID,
    .revision = 0,
};

// ACPI's root pointer, where the firmware's tables start (acpi/tables.h).
[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_rsdp_request rsdpRequest = {
    .id = LIMINE_RSDP_REQUEST_ID,
    .revision = 0,
};

// The other cores: Limine wakes each and parks it in its own memory until the kernel releases it. x2APIC where the
// CPU has it, as without it Limine skips every core whose APIC ID is past 0xfe (docs/research/SMP.md).
[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_mp_request mpRequest = {
    .id = LIMINE_MP_REQUEST_ID,
    .revision = 0,
    .flags = LIMINE_MP_REQUEST_X86_64_X2APIC,
};

[[gnu::used, gnu::section(".limine_requests_start")]]
static volatile uint64_t requestsStart[] = LIMINE_REQUESTS_START_MARKER;

[[gnu::used, gnu::section(".limine_requests_end")]]
static volatile uint64_t requestsEnd[] = LIMINE_REQUESTS_END_MARKER;

int bootReadHandOver(struct BootInfo *info) {
    const struct LimineAnswers answers = {
        .revisionSupported = LIMINE_BASE_REVISION_SUPPORTED(baseRevision),
        .memoryMap = memoryMapRequest.response,
        .directMap = directMapRequest.response,
        .kernelAddress = kernelAddressRequest.response,
        .framebuffers = framebufferRequest.response,
        .commandLine = commandLineRequest.response,
        .executableFile = kernelFileRequest.response,
        .rsdp = rsdpRequest.response,
        .mp = mpRequest.response,
    };
    return limineCopy(&answers, info);
}
