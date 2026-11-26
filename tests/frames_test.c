#include <string.h>

#include "arch/frames.h"
#include "test.h"

// A made-up stack: a frame at word i holds the caller's frame pointer, then its return address (x86-64 with frame
// pointers kept). The code range is the kernel's top 2 GB, so return addresses there count as the kernel's.
static uintptr_t stack[64];
static constexpr uintptr_t CODE_START = 0xffffffff80000000;
static constexpr uintptr_t CODE_END = 0xffffffff80100000;

static uintptr_t at(size_t word) {
    return (uintptr_t)&stack[word];
}

static void frame(size_t word, uintptr_t next, uintptr_t returnAddress) {
    stack[word] = next;
    stack[word + 1] = returnAddress;
}

static struct FrameBounds bounds(void) {
    return (struct FrameBounds){.low = at(0), .high = at(64), .codeStart = CODE_START, .codeEnd = CODE_END};
}

static uintptr_t found[32];

static size_t walk(uintptr_t start, size_t most) {
    struct FrameBounds limits = bounds();
    return framesWalk(start, &limits, found, most);
}

TEST(theChainIsWalkedToItsEnd) {
    frame(2, at(10), CODE_START + 0x10);
    frame(10, at(20), CODE_START + 0x20);
    frame(20, 0, CODE_START + 0x30);
    REQUIRE_EQUAL(walk(at(2), 32), (size_t)3);
    CHECK_EQUAL(found[0], CODE_START + 0x10);
    CHECK_EQUAL(found[1], CODE_START + 0x20);
    CHECK_EQUAL(found[2], CODE_START + 0x30);
}

// Past the kernel's code is the loader's, or garbage: not followed, not printed.
TEST(aReturnAddressOutsideTheCodeEndsTheWalk) {
    frame(2, at(10), CODE_START + 0x10);
    frame(10, at(20), CODE_END);
    frame(20, 0, CODE_START + 0x30);
    CHECK_EQUAL(walk(at(2), 32), (size_t)1);
    frame(10, at(20), CODE_START - 1);
    CHECK_EQUAL(walk(at(2), 32), (size_t)1);
    frame(10, at(20), CODE_END - 1);
    CHECK_EQUAL(walk(at(2), 32), (size_t)3);
}

// Every frame read lies inside the stack, both its words, so a broken chain cannot make the panic fault.
TEST(aFramePointerOutsideTheStackIsNotRead) {
    frame(2, at(62), CODE_START + 0x10);
    frame(62, 0, CODE_START + 0x20);
    CHECK_EQUAL(walk(at(2), 32), (size_t)2);
    frame(2, at(63), CODE_START + 0x10);
    CHECK_EQUAL(walk(at(2), 32), (size_t)1);
    frame(2, at(64), CODE_START + 0x10);
    CHECK_EQUAL(walk(at(2), 32), (size_t)1);
    CHECK_EQUAL(walk(at(63), 32), (size_t)0);
    CHECK_EQUAL(walk(at(0) - 16, 32), (size_t)0);
}

// x86 reads unaligned words without complaint, so the check is what stops it: here the misaligned frame holds words
// that would pass every other check.
TEST(aMisalignedFramePointerIsNotRead) {
    frame(2, at(10) + 4, CODE_START + 0x10);
    const uintptr_t lookingValid[2] = {0, CODE_START + 0x40};
    memcpy((char *)at(10) + 4, lookingValid, sizeof(lookingValid));
    CHECK_EQUAL(walk(at(2), 32), (size_t)1);
    CHECK_EQUAL(walk(at(10) + 4, 32), (size_t)0);
}

// Bounds too small for one frame: the top's distance to a frame is not computed below zero.
TEST(boundsTooSmallForAFrameHoldNone) {
    frame(0, 0, CODE_START + 0x10);
    struct FrameBounds limits = {.low = at(0), .high = 8, .codeStart = CODE_START, .codeEnd = CODE_END};
    CHECK_EQUAL(framesWalk(at(0), &limits, found, 32), (size_t)0);
}

// Stacks grow down, so each caller's frame is above: a chain that does not rise is a loop.
TEST(aChainThatDoesNotRiseEnds) {
    frame(2, at(10), CODE_START + 0x10);
    frame(10, at(2), CODE_START + 0x20);
    CHECK_EQUAL(walk(at(2), 32), (size_t)2);
    frame(10, at(10), CODE_START + 0x20);
    CHECK_EQUAL(walk(at(2), 32), (size_t)2);
}

TEST(theWalkStopsAtTheMostFramesAsked) {
    for (size_t word = 0; word < 60; word += 2) {
        frame(word, at(word + 2), CODE_START + word);
    }
    CHECK_EQUAL(walk(at(0), 5), (size_t)5);
    CHECK_EQUAL(found[4], CODE_START + 8);
    CHECK_EQUAL(walk(at(0), 0), (size_t)0);
}

TEST(noFramePointerHasNoFrames) {
    CHECK_EQUAL(walk(0, 32), (size_t)0);
}

// Bounds at the top of the address space: the end of a frame is checked without wrapping.
TEST(boundsAtTheTopDoNotWrap) {
    struct FrameBounds limits = {.low = UINTPTR_MAX - 31, .high = UINTPTR_MAX, .codeStart = 0, .codeEnd = 1};
    CHECK_EQUAL(framesWalk(UINTPTR_MAX - 7, &limits, found, 32), (size_t)0);
}
