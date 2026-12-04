// A new thread's first frame (arch/switch.h).
#include "arch/switch.h"

uintptr_t archSwitchFrameInit(uintptr_t top, SwitchStart *start, void *argument) {
    // 16 bytes left above the frame, so the start's call is made with the stack 16-byte aligned, as the ABI wants.
    struct SwitchFrame *frame = (struct SwitchFrame *)(top - 16) - 1;
    *frame = (struct SwitchFrame){
        .rbx = (uint64_t)(uintptr_t)start,
        .r12 = (uint64_t)(uintptr_t)argument,
        .returnAddress = (uint64_t)(uintptr_t)archThreadStart,
    };
    return (uintptr_t)frame;
}
