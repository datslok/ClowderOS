#include "arch/frames.h"

// A frame's two words: the caller's frame pointer, then the return address.
static constexpr uintptr_t FRAME_SIZE = 2 * sizeof(uintptr_t);

// Both words inside the bounds, checked without wrapping; aligned, as the CPU keeps frames.
static bool readable(uintptr_t frame, const struct FrameBounds *bounds) {
    return frame % sizeof(uintptr_t) == 0 && frame >= bounds->low && bounds->high >= FRAME_SIZE &&
           frame <= bounds->high - FRAME_SIZE;
}

size_t framesWalk(uintptr_t framePointer, const struct FrameBounds *bounds, uintptr_t *returnAddresses, size_t most) {
    size_t count = 0;
    uintptr_t frame = framePointer;
    while (count < most && readable(frame, bounds)) {
        const uintptr_t *words = (const uintptr_t *)frame;
        uintptr_t returnAddress = words[1];
        if (returnAddress < bounds->codeStart || returnAddress >= bounds->codeEnd) {
            break;
        }
        returnAddresses[count++] = returnAddress;
        if (words[0] <= frame) {
            break;
        }
        frame = words[0];
    }
    return count;
}
