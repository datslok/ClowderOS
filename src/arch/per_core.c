#include "arch/per_core.h"

#include "arch/cpu.h"
#include "lib/errno.h"
#include "lib/memory.h"

PER_CORE uintptr_t perCoreOffset;
PER_CORE unsigned perCoreNumber;

// The template's bounds and the boot core's room in .bss, the template's size, from the linker script.
extern char perCoreStart[];
extern char perCoreEnd[];
extern char perCoreBootCopy[];

size_t perCoreSize(void) {
    return (size_t)(perCoreEnd - perCoreStart);
}

void perCoreStartBoot(void) {
    memcpy(perCoreBootCopy, perCoreStart, perCoreSize());
    uintptr_t offset = (uintptr_t)perCoreBootCopy - (uintptr_t)perCoreStart;
    *(uintptr_t *)((uintptr_t)&perCoreOffset + offset) = offset;
    *(unsigned *)((uintptr_t)&perCoreNumber + offset) = 0;
    cpuWriteMsr(MSR_GS_BASE, offset);
    cpuWriteMsr(MSR_KERNEL_GS_BASE, 0);
}

// A word whose template keeps its first value while the boot core's copy is changed.
static constexpr uint64_t CHECK_TEMPLATE = 0x7e3a'1a7e;
static constexpr uint64_t CHECK_WRITTEN = 0xc0de'c0de;
PER_CORE static uint64_t checkWord = CHECK_TEMPLATE;

int perCoreCheck(void) {
    THIS_CORE(checkWord) = CHECK_WRITTEN;
    uint64_t *copy = THIS_CORE_POINTER(checkWord);
    bool inCopy = (uintptr_t)copy - (uintptr_t)&checkWord == (uintptr_t)perCoreBootCopy - (uintptr_t)perCoreStart;
    bool templateKept = *(volatile uint64_t *)&checkWord == CHECK_TEMPLATE;
    bool written = *(volatile uint64_t *)copy == CHECK_WRITTEN;
    THIS_CORE(checkWord) = CHECK_TEMPLATE;
    return inCopy && templateKept && written && thisCoreNumber() == 0 ? 0 : -EFAULT;
}
