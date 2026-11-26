// The version and date come from the makefile: the date is the last commit's, not the build's, so the same code gives
// the same kernel file byte for byte (Linux allows this with KBUILD_BUILD_TIMESTAMP). Linux's user@host is left out:
// no personal information in the kernel (CLAUDE.md rule 1).
#include "init/version.h"
#include "init/version_values.h"

#define STRINGIFY(value) #value
#define TO_STRING(value) STRINGIFY(value)
#define CLANG_VERSION TO_STRING(__clang_major__) "." TO_STRING(__clang_minor__) "." TO_STRING(__clang_patchlevel__)

const char kernelBanner[] = "ClowderOS, kernel Whisker " KERNEL_VERSION " (clang " CLANG_VERSION ") " KERNEL_DATE;
