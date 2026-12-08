// What a libc calls as it starts and prints: writev(2) and the segments it names (syscall/iovec.h), getrandom(2) and
// set_robust_list(2), against Linux v6.12's lib/iov_iter.c, drivers/char/random.c and kernel/futex/syscalls.c; and
// getcpu(2), against its kernel/sys.c. Windows'
// own addresses lie below 2^47, so they stand in for user memory; missing pages are the boot test's
// (tests/programs/startup_check.c).
#include "fake_core.h"
#include "lib/chacha20.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "mm/slab.h"
#include "syscall/getrandom.h"
#include "syscall/handlers.h"
#include "syscall/iovec.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t KERNEL_ADDRESS = 0xffff800000000000;

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static struct IoVector segment(const char *text) {
    return (struct IoVector){.base = address(text), .length = strlen(text)};
}

static struct Collected written;
static struct LogConsole writtenConsole;

static int64_t callWritev(uint64_t fd, uint64_t vectors, uint64_t count) {
    collectFromNow(&kernelLog, &writtenConsole, &written);
    struct InterruptFrame frame = {.rdi = fd, .rsi = vectors, .rdx = count};
    int64_t result = sysWritev(&frame);
    logRemoveConsole(&kernelLog, &writtenConsole);
    return result;
}

TEST(startupCallsAreRegisteredByLinuxsNumbers) {
    CHECK_EQUAL(syscallHandlers[20], sysWritev);
    CHECK_EQUAL(syscallHandlers[273], sysSetRobustList);
    CHECK_EQUAL(syscallHandlers[309], sysGetcpu);
    CHECK_EQUAL(syscallHandlers[318], sysGetrandom);
    CHECK_EQUAL(IOVEC_MAX, 1024u);
    CHECK_EQUAL(IOVEC_FAST, 8u);
}

// musl's own way: what was buffered, then the new text; empty segments skipped, the first and last included.
TEST(writevWritesItsSegmentsAsOne) {
    const struct IoVector vectors[] = {{}, segment("Hello"), {}, {}, segment(", world!\n"), {}};
    CHECK_EQUAL(callWritev(1, address(vectors), 6), 14);
    CHECK_EQUAL(written.text, "Hello, world!\n");
    CHECK_EQUAL(callWritev(2, address(&vectors[1]), 1), 5);
    CHECK_EQUAL(written.text, "Hello");
}

// The fd first, whatever the segments; more than 1024 before they are read; none is 0, unread; the count is Linux's
// unsigned by then, so 2^32 is none and 2^32 + 1 one.
TEST(writevRefusesInLinuxsOrder) {
    const struct IoVector vector = segment("x");
    CHECK_EQUAL(callWritev(3, KERNEL_ADDRESS, 1), (int64_t)-EBADF);
    CHECK_EQUAL(callWritev(1, KERNEL_ADDRESS, 1025), (int64_t)-EINVAL);
    CHECK_EQUAL(callWritev(1, KERNEL_ADDRESS, 1), (int64_t)-EFAULT);
    CHECK_EQUAL(callWritev(1, KERNEL_ADDRESS, 0), 0);
    CHECK_EQUAL(callWritev(1, KERNEL_ADDRESS, 0x100000000), 0);
    CHECK_EQUAL(callWritev(0x100000001, address(&vector), 0x100000001), 1);
}

// A length past a signed size is -EINVAL, a later segment's too; one outside user space -EFAULT; nothing written.
TEST(writevChecksEverySegmentBeforeWriting) {
    struct IoVector vectors[] = {segment("a"), {.base = KERNEL_ADDRESS, .length = 1}, segment("b")};
    CHECK_EQUAL(callWritev(1, address(vectors), 3), (int64_t)-EFAULT);
    vectors[2].length = 1ull << 63;
    CHECK_EQUAL(callWritev(1, address(vectors), 3), (int64_t)-EINVAL);
    CHECK_EQUAL(written.length, (size_t)0);
}

// Past 8 segments they need memory; here there is none.
TEST(writevWithoutMemoryForItsSegmentsIsRefused) {
    const struct IoVector vectors[9] = {segment("a")};
    kmallocUse(nullptr);
    CHECK_EQUAL(callWritev(1, address(vectors), 8), 1);
    CHECK_EQUAL(callWritev(1, address(vectors), 9), (int64_t)-ENOMEM);
}

static int64_t import(const struct IoVector *from, uint32_t count, struct IoVectors *vectors) {
    struct UserIterator iterator;
    int64_t total = iovecImport(address(from), count, vectors, &iterator);
    CHECK_EQUAL(iterator.left, total > 0 ? (uint64_t)total : 0);
    iovecRelease(vectors);
    return total;
}

// Several segments are cut where their sum passes MAX_RW_COUNT, those after to nothing.
TEST(segmentsAreCutAtTheMostACallMoves) {
    const struct IoVector from[] = {
        {.base = 0x1000, .length = 0x7fffe000}, {.base = 0x1000, .length = 0x3000}, {.base = 0x1000, .length = 5}};
    struct IoVectors vectors;
    CHECK_EQUAL(import(from, 3, &vectors), 0x7ffff000);
    CHECK_EQUAL(vectors.fast[0].length, 0x7fffe000ull);
    CHECK_EQUAL(vectors.fast[1].length, 0x1000ull);
    CHECK_EQUAL(vectors.fast[2].length, 0ull);
}

// A range leaving user space only past the cut: fine alone (__import_iovec_ubuf cuts first), -EFAULT beside another
// (__import_iovec checks first).
TEST(aLoneSegmentIsCutBeforeItsRangeIsChecked) {
    const struct IoVector from[] = {{.base = 0x1000, .length = INT64_MAX}, {}};
    struct IoVectors vectors;
    CHECK_EQUAL(import(from, 1, &vectors), 0x7ffff000);
    CHECK_EQUAL(import(from, 2, &vectors), (int64_t)-EFAULT);
    const struct IoVector empty = {.base = KERNEL_ADDRESS};
    CHECK_EQUAL(import(&empty, 1, &vectors), (int64_t)-EFAULT);
}

// Copies stopping inside a segment go on from there; the end gives what is left, then nothing.
TEST(anIteratorGoesOnWhereItStopped) {
    const struct IoVector vectors[] = {segment("abc"), segment("defg"), segment("h")};
    struct UserIterator iterator = {.vector = vectors, .left = 8};
    char text[9] = {};
    CHECK_EQUAL(iteratorCopyFromUser(&iterator, text, 2), (size_t)2);
    CHECK_EQUAL(iteratorCopyFromUser(&iterator, text + 2, 3), (size_t)3);
    CHECK_EQUAL(iterator.left, 3ull);
    CHECK_EQUAL(iteratorCopyFromUser(&iterator, text + 5, 4), (size_t)3);
    CHECK_EQUAL((const char *)text, "abcdefgh");
    CHECK_EQUAL(iteratorCopyFromUser(&iterator, text, 1), (size_t)0);
}

// The kernel's generator, stood in for: bytes 1 to 32, each draw counted.
static unsigned keysDrawn;

void getrandomKey(uint8_t key[CHACHA20_KEY_SIZE]) {
    keysDrawn++;
    for (size_t index = 0; index < CHACHA20_KEY_SIZE; index++) {
        key[index] = (uint8_t)(index + 1);
    }
}

static int64_t callGetrandom(uint64_t to, uint64_t size, uint64_t flags) {
    keysDrawn = 0;
    struct InterruptFrame frame = {.rdi = to, .rsi = size, .rdx = flags};
    return sysGetrandom(&frame);
}

TEST(getrandomGivesAShortAnswerFromTheKey) {
    uint8_t bytes[33];
    memset(bytes, 0xcc, sizeof(bytes));
    CHECK_EQUAL(callGetrandom(address(bytes), 5, 0), 5);
    CHECK_EQUAL(bytes[4], 5);
    CHECK_EQUAL(bytes[5], 0xcc);
    CHECK_EQUAL(callGetrandom(address(bytes), 32, 0), 32);
    CHECK_EQUAL(bytes[31], 32);
    CHECK_EQUAL(bytes[32], 0xcc);
    CHECK_EQUAL(keysDrawn, 1u);
}

// Past 32 bytes: ChaCha20's blocks under one key, never the key itself.
TEST(getrandomGivesALongAnswerFromAStreamOfItsOwn) {
    uint8_t bytes[101];
    memset(bytes, 0xcc, sizeof(bytes));
    CHECK_EQUAL(callGetrandom(address(bytes), 100, 0), 100);
    CHECK_EQUAL(keysDrawn, 1u);
    uint8_t key[CHACHA20_KEY_SIZE];
    getrandomKey(key);
    const uint8_t nonce[CHACHA20_NONCE_SIZE] = {};
    uint8_t stream[2 * CHACHA20_BLOCK_SIZE];
    chacha20Block(key, 0, nonce, stream);
    chacha20Block(key, 1, nonce, stream + CHACHA20_BLOCK_SIZE);
    CHECK(memcmp(bytes, stream, 100) == 0);
    CHECK_EQUAL(bytes[100], 0xcc);
    CHECK_EQUAL(callGetrandom(address(bytes), 33, 0), 33);
    CHECK(memcmp(bytes, stream, 33) == 0);
}

// The flags first, an unsigned int; GRND_RANDOM and GRND_INSECURE exclude each other; then the range, a size of 0 too.
TEST(getrandomRefusesInLinuxsOrder) {
    uint8_t byte = 0;
    for (uint64_t flags = 0; flags < 6; flags++) {
        CHECK_EQUAL(callGetrandom(address(&byte), 1, flags), 1);
    }
    CHECK_EQUAL(callGetrandom(address(&byte), 1, 0x100000000), 1);
    CHECK_EQUAL(callGetrandom(KERNEL_ADDRESS, 1, 6), (int64_t)-EINVAL);
    CHECK_EQUAL(callGetrandom(KERNEL_ADDRESS, 1, 7), (int64_t)-EINVAL);
    CHECK_EQUAL(callGetrandom(KERNEL_ADDRESS, 1, 8), (int64_t)-EINVAL);
    CHECK_EQUAL(callGetrandom(KERNEL_ADDRESS, 0, 0), (int64_t)-EFAULT);
    CHECK_EQUAL(callGetrandom(KERNEL_ADDRESS, 1, 0), (int64_t)-EFAULT);
    CHECK_EQUAL(callGetrandom(0, 0, 0), 0);
    CHECK_EQUAL(keysDrawn, 0u);
}

static int64_t callGetcpu(uint64_t core, uint64_t node) {
    struct InterruptFrame frame = {.rdi = core, .rsi = node, .rdx = KERNEL_ADDRESS};
    return sysGetcpu(&frame);
}

// The tests' one core is 0. Null is skipped; a bad pointer is -EFAULT, the other written all the same.
TEST(getcpuTellsTheCoreAndItsNode) {
    uint32_t told[4] = {7, 7, 7, 7};
    CHECK_EQUAL(callGetcpu(address(&told[0]), address(&told[2])), 0);
    CHECK_EQUAL(told[0], 0u);
    CHECK_EQUAL(told[1], 7u);
    CHECK_EQUAL(told[2], 0u);
    CHECK_EQUAL(told[3], 7u);
    CHECK_EQUAL(callGetcpu(0, 0), 0);
    CHECK_EQUAL(callGetcpu(KERNEL_ADDRESS, address(&told[1])), (int64_t)-EFAULT);
    CHECK_EQUAL(told[1], 0u);
    CHECK_EQUAL(callGetcpu(address(&told[3]), KERNEL_ADDRESS), (int64_t)-EFAULT);
    CHECK_EQUAL(told[3], 0u);
}

static struct FakeCore core;

// Only a head of 24 bytes; a refusal keeps the address set before, and none is read.
TEST(setRobustListKeepsTheAddress) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct InterruptFrame frame = {.rdi = KERNEL_ADDRESS, .rsi = 24};
    CHECK_EQUAL(sysSetRobustList(&frame), 0);
    CHECK_EQUAL(currentThread()->robustList, KERNEL_ADDRESS);
    frame = (struct InterruptFrame){.rdi = 0x1000, .rsi = 12};
    CHECK_EQUAL(sysSetRobustList(&frame), (int64_t)-EINVAL);
    CHECK_EQUAL(currentThread()->robustList, KERNEL_ADDRESS);
}
