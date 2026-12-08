#include "arch/retpoline.h"

#include "arch/patch.h"
#include "lib/errno.h"
#include "lib/memory.h"

static constexpr uint8_t CS_PREFIX = 0x2e;
static constexpr uint8_t CALL_OPCODE = 0xe8;
static constexpr uint8_t JUMP_OPCODE = 0xe9;

// Linux's bytes (emit_indirect). A plain call is padded in front, so it returns where the thunk's did; after a plain
// jump, int3 stops a CPU running straight on.
static const uint8_t CALLS[][RETPOLINE_LENGTH] = {
    [INDIRECT_LFENCE] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xd3},
    [INDIRECT_PLAIN] = {CS_PREFIX, CS_PREFIX, CS_PREFIX, 0x41, 0xff, 0xd3},
};
static const uint8_t JUMPS[][RETPOLINE_LENGTH] = {
    [INDIRECT_LFENCE] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xe3},
    [INDIRECT_PLAIN] = {0x41, 0xff, 0xe3, 0xcc, 0xcc, 0xcc},
};

static uintptr_t placeAt(const struct RetpolineCode *code, size_t index) {
    return (uintptr_t)&code->places[index] + (uintptr_t)(intptr_t)code->places[index];
}

static bool reachesThunk(const struct RetpolineCode *code, uintptr_t place) {
    const uint8_t *bytes = (const uint8_t *)place;
    int32_t distance;
    memcpy(&distance, bytes + 2, sizeof(distance));
    return bytes[0] == CS_PREFIX && (bytes[1] == CALL_OPCODE || bytes[1] == JUMP_OPCODE) &&
           place + RETPOLINE_LENGTH + (uintptr_t)(intptr_t)distance == code->thunk;
}

static bool placeIsValid(const struct RetpolineCode *code, uintptr_t place) {
    return place >= code->start && place < code->end && RETPOLINE_LENGTH <= code->end - place &&
           reachesThunk(code, place);
}

int retpolineApply(const struct RetpolineCode *code) {
    if (code->count == 0) {
        return -EINVAL;
    }
    for (size_t index = 0; index < code->count; index++) {
        if (!placeIsValid(code, placeAt(code, index))) {
            return -EINVAL;
        }
    }
    if (code->form == INDIRECT_RETPOLINE) {
        return 0;
    }
    for (size_t index = 0; index < code->count; index++) {
        uintptr_t place = placeAt(code, index);
        bool isCall = ((const uint8_t *)place)[1] == CALL_OPCODE;
        patchWrite(place, code->toWritable, isCall ? CALLS[code->form] : JUMPS[code->form], RETPOLINE_LENGTH);
    }
    return 0;
}

bool retpolineHolds(const struct RetpolineCode *code) {
    for (size_t index = 0; index < code->count; index++) {
        uintptr_t place = placeAt(code, index);
        bool holds = code->form == INDIRECT_RETPOLINE
                         ? reachesThunk(code, place)
                         : memcmp((const void *)place, CALLS[code->form], RETPOLINE_LENGTH) == 0 ||
                               memcmp((const void *)place, JUMPS[code->form], RETPOLINE_LENGTH) == 0;
        if (!holds) {
            return false;
        }
    }
    return true;
}
