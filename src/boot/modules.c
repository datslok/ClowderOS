// The loader's modules, found by name (boot/boot.h).
#include "boot/boot.h"

static bool sameName(const char *left, const char *right) {
    size_t index = 0;
    while (left[index] != '\0' && left[index] == right[index]) {
        index++;
    }
    return left[index] == right[index];
}

const struct BootModule *bootModuleFind(const struct BootInfo *info, const char *name) {
    for (size_t index = 0; index < info->moduleCount; index++) {
        if (sameName(info->modules[index].name, name)) {
            return &info->modules[index];
        }
    }
    return nullptr;
}
