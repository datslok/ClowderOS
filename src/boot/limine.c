// Limine's hand-over (external/limine-protocol/PROTOCOL.md): the kernel leaves requests in its image, between a
// start and an end marker, and Limine fills in each one's response before jumping in. The copy into our own boot
// information is limine_copy.c's, tested on Windows; this file only holds the requests a real Limine answers.
#include "arch/sections.h"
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

// The files the configuration's module_path lines name: programs, for now.
[[gnu::used, gnu::section(".limine_requests")]]
static volatile struct limine_module_request moduleRequest = {
    .id = LIMINE_MODULE_REQUEST_ID,
    .revision = 0,
};

// No MP request: Limine then never touches the other cores ("This will not be done if this request is not
// present"), and the kernel wakes them through its own trampoline (docs/research/TRAMPOLINE.md).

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
        .modules = moduleRequest.response,
        .kernelRunsAt = (uintptr_t)kernelCodeStart,
    };
    return limineCopy(&answers, info);
}
