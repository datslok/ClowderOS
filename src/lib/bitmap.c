#include "lib/bitmap.h"

#include "lib/format.h"

size_t bitmapFormatList(char *text, size_t size, const uint64_t *map, size_t bits) {
    size_t length = 0;
    if (size > 0) {
        text[0] = '\0';
    }
    size_t first = bitmapNext(map, bits, 0);
    while (first < bits) {
        size_t last = first;
        while (last + 1 < bits && bitmapTest(map, last + 1)) {
            last++;
        }
        const char *comma = length > 0 ? "," : "";
        char *at = length < size ? text + length : nullptr;
        size_t room = length < size ? size - length : 0;
        if (last == first) {
            length += formatText(at, room, "%s%zu", comma, first);
        } else {
            length += formatText(at, room, "%s%zu-%zu", comma, first, last);
        }
        first = bitmapNext(map, bits, last + 1);
    }
    return length;
}
