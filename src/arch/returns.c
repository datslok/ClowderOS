#include "arch/returns.h"

#include "arch/patch.h"
#include "lib/errno.h"
#include "lib/memory.h"

// Linux's bytes (patch_return): after the return, int3 stops a CPU running straight on.
static const uint8_t PLAIN_RETURN[THUNK_BRANCH_LENGTH] = {0xc3, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc};

static bool isJump(uintptr_t place) {
    return ((const uint8_t *)place)[1] == JUMP_OPCODE;
}

static bool keepsJump(const struct ReturnCode *code, uintptr_t place) {
    return code->avoidFirstHalf && itsReaches(place);
}

static bool codeIsValid(const struct ReturnCode *code) {
    if (!thunkPlacesAreValid(&code->places) || itsReaches(code->places.thunk)) {
        return false;
    }
    for (size_t index = 0; index < code->places.count; index++) {
        if (!isJump(thunkPlaceAt(&code->places, index))) {
            return false;
        }
    }
    return true;
}

int returnsApply(const struct ReturnCode *code) {
    if (!codeIsValid(code)) {
        return -EINVAL;
    }
    int kept = 0;
    for (size_t index = 0; index < code->places.count; index++) {
        uintptr_t place = thunkPlaceAt(&code->places, index);
        if (keepsJump(code, place)) {
            kept++;
        } else {
            patchWrite(place, code->places.toWritable, PLAIN_RETURN, sizeof(PLAIN_RETURN));
        }
    }
    return kept;
}

bool returnsHold(const struct ReturnCode *code) {
    for (size_t index = 0; index < code->places.count; index++) {
        uintptr_t place = thunkPlaceAt(&code->places, index);
        bool holds = keepsJump(code, place) ? isJump(place) && thunkPlaceReaches(place, code->places.thunk)
                                            : memcmp((const void *)place, PLAIN_RETURN, sizeof(PLAIN_RETURN)) == 0;
        if (!holds) {
            return false;
        }
    }
    return true;
}
