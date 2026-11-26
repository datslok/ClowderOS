#include "lib/memory.h"

#include <stdint.h>

// Each function is no_builtin: the compiler would otherwise see its loops as the very call it implements and call
// itself forever.

// A word read or written at any address, any type's bytes: what the copying loops step by.
typedef uint64_t UnalignedWord [[gnu::aligned(1), gnu::may_alias]];

// rep stosb: on CPUs with fast string operations (ERMS, which Zen 4 has) one instruction fills any size at full
// speed, as Linux's memset does (docs/research/MEMORY.md).
[[clang::no_builtin]] void *memset(void *destination, int value, size_t size) {
    void *cursor = destination;
    __asm__ volatile("rep stosb" : "+D"(cursor), "+c"(size) : "a"(value) : "memory");
    return destination;
}

// Words by rep movsq, then the last bytes by rep movsb: on Zen 3 and 4 rep movsb runs at about 4 GB/s instead of
// about 111 GB/s when the two are a little apart within a page (glibc bug 30994), so Xen copies by rep movsq.
static void copyForward(void *destination, const void *source, size_t size) {
    size_t words = size / sizeof(uint64_t);
    size_t bytes = size % sizeof(uint64_t);
    __asm__ volatile("rep movsq; mov %[bytes], %%rcx; rep movsb"
                     : "+D"(destination), "+S"(source), "+c"(words)
                     : [bytes] "r"(bytes)
                     : "memory");
}

[[clang::no_builtin]] void *memcpy(void *restrict destination, const void *restrict source, size_t size) {
    copyForward(destination, source, size);
    return destination;
}

// Backward rep movs is slow on Zen (glibc bug 30994), so the rare backward move steps by words from the end.
static void copyBackward(unsigned char *destination, const unsigned char *source, size_t size) {
    while (size >= sizeof(uint64_t)) {
        size -= sizeof(uint64_t);
        *(UnalignedWord *)(destination + size) = *(const UnalignedWord *)(source + size);
    }
    while (size > 0) {
        size--;
        destination[size] = source[size];
    }
}

// Forward unless the destination starts inside the source: a forward copy reads each byte before it is written over
// whenever the destination is below the source (rep movs is defined byte by byte, in order).
[[clang::no_builtin]] void *memmove(void *destination, const void *source, size_t size) {
    uintptr_t distance = (uintptr_t)destination - (uintptr_t)source;
    if (distance >= size) {
        copyForward(destination, source, size);
    } else {
        copyBackward(destination, source, size);
    }
    return destination;
}

// Word by word while equal, then the bytes of the word that differs.
[[clang::no_builtin]] int memcmp(const void *left, const void *right, size_t size) {
    const unsigned char *leftBytes = left;
    const unsigned char *rightBytes = right;
    size_t index = 0;
    while (index + sizeof(uint64_t) <= size &&
           *(const UnalignedWord *)(leftBytes + index) == *(const UnalignedWord *)(rightBytes + index)) {
        index += sizeof(uint64_t);
    }
    for (; index < size; index++) {
        if (leftBytes[index] != rightBytes[index]) {
            return leftBytes[index] - rightBytes[index];
        }
    }
    return 0;
}
