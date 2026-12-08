#include "arch/thunk_places.h"

#include "arch/patch.h"
#include "lib/memory.h"

uintptr_t thunkPlaceAt(const struct ThunkPlaces *places, size_t index) {
    return (uintptr_t)&places->rows[index] + (uintptr_t)(intptr_t)places->rows[index];
}

bool thunkPlaceReaches(uintptr_t place, uintptr_t target) {
    const uint8_t *bytes = (const uint8_t *)place;
    int32_t distance;
    memcpy(&distance, bytes + 2, sizeof(distance));
    return bytes[0] == CS_PREFIX && (bytes[1] == CALL_OPCODE || bytes[1] == JUMP_OPCODE) &&
           place + THUNK_BRANCH_LENGTH + (uintptr_t)(intptr_t)distance == target;
}

bool thunkPlaceCanReach(uintptr_t place, uintptr_t target) {
    intptr_t distance = (intptr_t)(target - (place + THUNK_BRANCH_LENGTH));
    return distance >= INT32_MIN && distance <= INT32_MAX;
}

void thunkPlaceRedirect(const struct ThunkPlaces *places, uintptr_t place, uintptr_t target) {
    uint8_t bytes[THUNK_BRANCH_LENGTH] = {CS_PREFIX, ((const uint8_t *)place)[1]};
    int32_t distance = (int32_t)(target - (place + THUNK_BRANCH_LENGTH));
    memcpy(bytes + 2, &distance, sizeof(distance));
    patchWrite(place, places->toWritable, bytes, sizeof(bytes));
}

static bool placeIsValid(const struct ThunkPlaces *places, uintptr_t place) {
    return place >= places->start && place < places->end && THUNK_BRANCH_LENGTH <= places->end - place &&
           thunkPlaceReaches(place, places->thunk);
}

bool thunkPlacesAreValid(const struct ThunkPlaces *places) {
    for (size_t index = 0; index < places->count; index++) {
        if (!placeIsValid(places, thunkPlaceAt(places, index))) {
            return false;
        }
    }
    return places->count != 0;
}
