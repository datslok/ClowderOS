#include "syscall/rseq.h"

#include "arch/interrupt_flag.h"
#include "arch/syscall.h"
#include "arch/user_access.h"
#include "irq/user_fault.h"
#include "lib/errno.h"
#include "lib/rseq.h"
#include "syscall/handlers.h"

#include <stddef.h>

// The kernel's fields on either side of the section's address, which is the thread's to write.
static constexpr size_t CORES_SIZE = offsetof(struct RseqArea, section);
static constexpr size_t NODE_AT = offsetof(struct RseqArea, node);
static constexpr size_t NODE_SIZE = offsetof(struct RseqArea, sliceControl) - NODE_AT;

// Linux's rseq_v2: an area larger than the first 32 bytes asks for the newer behaviour.
static bool isExtended(const struct RseqState *state) {
    return state->size > RSEQ_ORIGINAL_SIZE;
}

// The node is always 0 without NUMA, the concurrency ID until threads share a space (clone, ROADMAP.md).
static bool writeIds(uint64_t area, uint32_t coreStart, uint32_t core) {
    const uint32_t cores[] = {coreStart, core};
    const uint32_t nodeAndConcurrencyId[] = {0, 0};
    static_assert(sizeof(cores) == CORES_SIZE && sizeof(nodeAndConcurrencyId) == NODE_SIZE);
    return copyToUser(area, cores, CORES_SIZE) == 0 && copyToUser(area + NODE_AT, nodeAndConcurrencyId, NODE_SIZE) == 0;
}

// The kernel's fields still hold what it wrote last.
static bool idsIntact(const struct RseqArea *area, uint32_t core) {
    return area->coreStart == core && area->core == core && area->node == 0 && area->concurrencyId == 0;
}

// The abort address must lie in user memory, as iret would return to a kernel one, and follow the signature the thread
// registered, so a forged section cannot send the thread anywhere else.
static bool abortAllowed(const struct RseqState *state, uint64_t abort) {
    uint32_t signature;
    return abort < USER_SPACE_END && abort >= sizeof(signature) &&
           copyFromUser(&signature, abort - sizeof(signature), sizeof(signature)) == 0 && signature == state->signature;
}

// Linux's rseq_update_user_cs: the thread sent to the abort address if it was inside the section at address; the
// section cleared either way. Other nonsense in a section is the program's own problem, as on Linux.
static bool leaveSection(const struct RseqState *state, struct InterruptFrame *frame, uint64_t address) {
    // Checked before the fields' offset is added, which could wrap.
    if (address >= USER_SPACE_END) {
        return false;
    }
    struct RseqSection section;
    static constexpr size_t START_AT = offsetof(struct RseqSection, start);
    if (copyFromUser(&section.start, address + START_AT, sizeof(section) - START_AT) != 0) {
        return false;
    }
    bool inside = frame->rip - section.start < section.size;
    if (inside && !abortAllowed(state, section.abort)) {
        return false;
    }
    const uint64_t none = 0;
    if (copyToUser(state->area + offsetof(struct RseqArea, section), &none, sizeof(none)) != 0) {
        return false;
    }
    if (inside) {
        frame->rip = section.abort;
    }
    return true;
}

// Linux keeps flags for "interrupted in user mode" and "core changed" (struct rseq_event); the frame's vector and the
// core last written say the same here. A critical section may make no system call, so only an interrupt leaves one.
bool rseqResume(struct Thread *thread, struct InterruptFrame *frame, uint32_t core) {
    struct RseqState *state = &thread->rseq;
    bool interrupted = frame->vector != SYSCALL_FRAME_VECTOR;
    // With the first size the core is written after every switch: TCMalloc writes over it and relies on that.
    bool writes = !isExtended(state) || core != state->core;
    if (!interrupted && !writes) {
        return true;
    }
    struct RseqArea area;
    if (copyFromUser(&area, state->area, sizeof(area)) != 0) {
        return false;
    }
    if (writes) {
        if ((isExtended(state) && !idsIntact(&area, state->core)) || !writeIds(state->area, core, core)) {
            return false;
        }
        state->core = core;
    }
    return !interrupted || area.section == 0 || leaveSection(state, frame, area.section);
}

// Interrupts off, as Linux's rseq_reset: a switch halfway would mark a registration half written.
static void setState(struct Thread *thread, struct RseqState state) {
    uint64_t flags = cpuInterruptsSave();
    thread->rseq = state;
    cpuInterruptsRestore(flags);
}

static int64_t unregister(struct Thread *thread, uint64_t area, uint32_t size, unsigned flags, uint32_t signature) {
    const struct RseqState *state = &thread->rseq;
    if ((flags & ~RSEQ_FLAG_UNREGISTER) != 0 || state->area == 0 || area != state->area || size != state->size) {
        return -EINVAL;
    }
    if (signature != state->signature) {
        return -EPERM;
    }
    if (!writeIds(area, 0, RSEQ_CORE_UNINITIALIZED)) {
        thread->fatalSignal = SIGNAL_SEGV;
        return -EFAULT;
    }
    setState(thread, (struct RseqState){});
    return 0;
}

// Linux's rseq_length_valid: the first size, or room for all that AT_RSEQ_FEATURE_SIZE told of.
static bool sizeValid(uint64_t area, uint32_t size) {
    if (size == RSEQ_ORIGINAL_SIZE) {
        return area % RSEQ_ORIGINAL_SIZE == 0;
    }
    return size >= RSEQ_FEATURE_SIZE && area % RSEQ_ALIGN == 0;
}

// RSEQ_FLAG_SLICE_EXT_DEFAULT_ON is taken, and the area's flags then say there is no such extension, as Linux with it
// off.
int64_t sysRseq(struct InterruptFrame *frame) {
    struct Thread *thread = currentThread();
    const struct RseqState *state = &thread->rseq;
    uint64_t area = syscallArgument(frame, 0);
    uint32_t size = (uint32_t)syscallArgument(frame, 1);
    unsigned flags = (unsigned)syscallArgument(frame, 2);
    uint32_t signature = (uint32_t)syscallArgument(frame, 3);
    if ((flags & RSEQ_FLAG_UNREGISTER) != 0) {
        return unregister(thread, area, size, flags, signature);
    }
    if ((flags & ~RSEQ_FLAG_SLICE_EXT_DEFAULT_ON) != 0) {
        return -EINVAL;
    }
    if (state->area != 0) {
        if (area != state->area || size != state->size) {
            return -EINVAL;
        }
        return signature != state->signature ? -EPERM : -EBUSY;
    }
    if (!sizeValid(area, size)) {
        return -EINVAL;
    }
    // A section left there by the memory's last user is cleared too, as older libcs reuse it for new threads.
    const struct RseqArea fresh = {.coreStart = RSEQ_CORE_UNINITIALIZED, .core = RSEQ_CORE_UNINITIALIZED};
    if (!userAccessOk(area, size) || copyToUser(area, &fresh, offsetof(struct RseqArea, sliceControl)) != 0) {
        return -EFAULT;
    }
    // As if switched out, so the way back from this call writes the core.
    setState(thread, (struct RseqState){
                         .area = area,
                         .size = size,
                         .signature = signature,
                         .core = RSEQ_CORE_UNINITIALIZED,
                         .switchedOut = true,
                     });
    return 0;
}
