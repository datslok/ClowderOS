#include "arch/retpoline.h"

#include "arch/patch.h"
#include "lib/errno.h"
#include "lib/memory.h"

// Linux's bytes (emit_indirect). A plain call is padded in front, so it returns where the thunk's did; after a plain
// jump, int3 stops a CPU running straight on.
static const uint8_t CALLS[][THUNK_BRANCH_LENGTH] = {
    [INDIRECT_LFENCE] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xd3},
    [INDIRECT_PLAIN] = {CS_PREFIX, CS_PREFIX, CS_PREFIX, 0x41, 0xff, 0xd3},
};
static const uint8_t JUMPS[][THUNK_BRANCH_LENGTH] = {
    [INDIRECT_LFENCE] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xe3},
    [INDIRECT_PLAIN] = {0x41, 0xff, 0xe3, 0xcc, 0xcc, 0xcc},
};

// The last bytes of the plain call and jump. Linux looks at byte 2 for both (cpu_wants_indirect_its_thunk_at), as if
// the call had no padding; here a call ending in the next line is judged by that line.
static constexpr size_t PLAIN_CALL_LAST = 5;
static constexpr size_t PLAIN_JUMP_LAST = 2;

// jmp *%r11, int3: eight fill a cache line's second half (tools/thunk_places.py).
static const uint8_t ITS_JUMP[] = {0x41, 0xff, 0xe3, 0xcc};
static constexpr size_t ITS_JUMPS_A_LINE = 8;

static uintptr_t itsJumpAt(const struct RetpolineCode *code, size_t index) {
    return code->itsJumps + index / ITS_JUMPS_A_LINE * 64 + 32 + index % ITS_JUMPS_A_LINE * sizeof(ITS_JUMP);
}

static bool itsReachesPlain(uintptr_t place, bool isCall) {
    return itsReaches(place + (isCall ? PLAIN_CALL_LAST : PLAIN_JUMP_LAST));
}

static bool movesFirstHalf(const struct RetpolineCode *code) {
    return code->form == INDIRECT_PLAIN && code->avoidFirstHalf;
}

static bool isCompiledCall(uintptr_t place) {
    return ((const uint8_t *)place)[1] == CALL_OPCODE;
}

// Asked on every CPU, so a build with too few jumps never waits for one with ITS to be seen.
static bool jumpsSuffice(const struct RetpolineCode *code) {
    size_t needed = 0;
    for (size_t index = 0; index < code->places.count; index++) {
        uintptr_t place = thunkPlaceAt(&code->places, index);
        needed += itsReachesPlain(place, isCompiledCall(place));
    }
    return code->itsJumps % 64 == 0 && needed <= code->itsLines * ITS_JUMPS_A_LINE;
}

static void writeBranch(const struct RetpolineCode *code, uintptr_t place, uintptr_t target) {
    uint8_t bytes[THUNK_BRANCH_LENGTH] = {CS_PREFIX, ((const uint8_t *)place)[1]};
    int32_t distance = (int32_t)(target - (place + THUNK_BRANCH_LENGTH));
    memcpy(bytes + 2, &distance, sizeof(distance));
    patchWrite(place, code->places.toWritable, bytes, sizeof(bytes));
}

int retpolineApply(const struct RetpolineCode *code) {
    if (!thunkPlacesAreValid(&code->places) || !jumpsSuffice(code)) {
        return -EINVAL;
    }
    if (code->form == INDIRECT_RETPOLINE) {
        return 0;
    }
    int moved = 0;
    for (size_t index = 0; index < code->places.count; index++) {
        uintptr_t place = thunkPlaceAt(&code->places, index);
        bool isCall = isCompiledCall(place);
        if (movesFirstHalf(code) && itsReachesPlain(place, isCall)) {
            writeBranch(code, place, itsJumpAt(code, (size_t)moved));
            moved++;
        } else {
            patchWrite(place, code->places.toWritable, isCall ? CALLS[code->form] : JUMPS[code->form],
                       THUNK_BRANCH_LENGTH);
        }
    }
    return moved;
}

static bool holdsMoved(uintptr_t place, uintptr_t jump) {
    return thunkPlaceReaches(place, jump) && memcmp((const void *)jump, ITS_JUMP, sizeof(ITS_JUMP)) == 0;
}

bool retpolineHolds(const struct RetpolineCode *code) {
    size_t moved = 0;
    for (size_t index = 0; index < code->places.count; index++) {
        uintptr_t place = thunkPlaceAt(&code->places, index);
        if (code->form == INDIRECT_RETPOLINE) {
            if (!thunkPlaceReaches(place, code->places.thunk)) {
                return false;
            }
            continue;
        }
        bool isCall = memcmp((const void *)place, CALLS[code->form], THUNK_BRANCH_LENGTH) == 0;
        if (isCall || memcmp((const void *)place, JUMPS[code->form], THUNK_BRANCH_LENGTH) == 0) {
            if (movesFirstHalf(code) && itsReachesPlain(place, isCall)) {
                return false;
            }
        } else if (!movesFirstHalf(code) || !holdsMoved(place, itsJumpAt(code, moved++))) {
            return false;
        }
    }
    return true;
}
