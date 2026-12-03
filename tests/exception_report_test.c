#include <string.h>

#include "arch/idt.h"
#include "irq/exceptions.h"
#include "lib/symbols.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

// What a kernel fault prints before its panic, Linux's oops lines to the letter: arch/x86/mm/fault.c's
// show_fault_oops, arch/x86/kernel/dumpstack.c's __die_header, show_ip, show_opcodes and show_iret_regs,
// arch/x86/kernel/process_64.c's __show_regs (docs/research/INTERRUPTS.md).

static char storage[16384];
static struct Log log;
static struct Collected collected;
static struct LogConsole console;
static struct InterruptFrame frame;
static unsigned char code[64];

static struct ExceptionState state(unsigned vector, uint64_t errorCode, uint64_t cr2) {
    frame = (struct InterruptFrame){
        .rax = 0xa,
        .rbx = 0xb,
        .rcx = 0xc,
        .rdx = 0xd,
        .rsi = 0x51,
        .rdi = 0xd1,
        .rbp = 0xffffc90000003f00,
        .r8 = 0x8,
        .r9 = 0x9,
        .r10 = 0x10,
        .r11 = 0x11,
        .r12 = 0x12,
        .r13 = 0x13,
        .r14 = 0x14,
        .r15 = 0x15,
        .vector = vector,
        .errorCode = errorCode,
        .rip = 0xffffffff80001234,
        .cs = 0x10,
        .rflags = 0x10246,
        .rsp = 0xffffc90000003e58,
        .ss = 0x18,
    };
    for (unsigned index = 0; index < sizeof(code); index++) {
        code[index] = (unsigned char)index;
    }
    return (struct ExceptionState){
        .frame = &frame,
        .cr0 = 0x80050033,
        .cr2 = cr2,
        .cr3 = 0x1234000,
        .cr4 = 0x3006b0,
        .code = code,
    };
}

static const char *report(const struct ExceptionState *fault, const struct SymbolTable *symbols) {
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)},
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    collected = (struct Collected){0};
    console = (struct LogConsole){.write = collectWrite, .context = &collected};
    logAddConsole(&log, &console);
    exceptionReport(&log, fault, symbols);
    return collected.text;
}

static bool has(const char *text, const char *line) {
    return strstr(text, line) != nullptr;
}

TEST(aPageFaultSaysLinuxsThreeLines) {
    struct ExceptionState fault = state(14, 0x2, 0xffff888000000000);
    const char *text = report(&fault, nullptr);
    CHECK(has(text, "] BUG: unable to handle page fault for address: ffff888000000000\n"));
    CHECK(has(text, "] #PF: supervisor write access in kernel mode\n"));
    CHECK(has(text, "] #PF: error_code(0x0002) - not-present page\n"));
    CHECK(has(text, "] Oops: Oops: 0002 [#1]\n"));
}

TEST(aFaultBelowTheFirstPageIsANullDereference) {
    struct ExceptionState fault = state(14, 0x0, 0x10);
    const char *text = report(&fault, nullptr);
    CHECK(has(text, "] BUG: kernel NULL pointer dereference, address: 0000000000000010\n"));
    CHECK(has(text, "] #PF: supervisor read access in kernel mode\n"));
}

// Linux's order: not present, reserved bit, protection key, else a permissions violation.
TEST(aPageFaultsReasonIsLinuxs) {
    struct ExceptionState fault = state(14, 0x3, 0xffffffff80100000);
    CHECK(has(report(&fault, nullptr), "] #PF: error_code(0x0003) - permissions violation\n"));
    fault = state(14, 0x9, 0xffffffff80100000);
    CHECK(has(report(&fault, nullptr), "] #PF: error_code(0x0009) - reserved bit violation\n"));
    fault = state(14, 0x21, 0xffffffff80100000);
    CHECK(has(report(&fault, nullptr), "] #PF: error_code(0x0021) - protection keys violation\n"));
}

// A fetch from a present page refused: no-execute in the kernel's half, SMEP in the user half.
TEST(aRefusedFetchSaysNoExecuteOrSmep) {
    struct ExceptionState fault = state(14, 0x11, 0xffffffff80100000);
    const char *text = report(&fault, nullptr);
    CHECK(has(text, "] kernel tried to execute NX-protected page - exploit attempt? (uid: 0)\n"));
    CHECK(has(text, "] #PF: supervisor instruction fetch in kernel mode\n"));
    fault = state(14, 0x11, 0x400000);
    CHECK(has(report(&fault, nullptr), "] unable to execute userspace code (SMEP?) (uid: 0)\n"));
}

TEST(otherExceptionsAreNamedInTheOopsLine) {
    struct ExceptionState fault = state(6, 0, 0);
    const char *text = report(&fault, nullptr);
    CHECK(has(text, "] Oops: invalid opcode: 0000 [#1]\n"));
    CHECK(!has(text, "#PF"));
    CHECK(!has(text, "BUG:"));
    fault = state(13, 0x1234, 0);
    CHECK(has(report(&fault, nullptr), "] Oops: general protection fault: 1234 [#1]\n"));
}

// Linux's %pS: the symbol holding RIP itself (not RIP less 1: it is where the fault was, not a return address).
TEST(ripIsNamedFromTheSymbols) {
    static struct Symbol entries[4];
    static char names[64];
    struct SymbolTable symbols;
    symbolsInit(&symbols, entries, 4, names, sizeof(names));
    symbolsAdd(&symbols, 0xffffffff80001200, 0x40, SYMBOL_FUNCTION, "runPanicTests", 13);
    symbolsFinish(&symbols);
    struct ExceptionState fault = state(6, 0, 0);
    CHECK(has(report(&fault, &symbols), "] RIP: 0010:runPanicTests+0x34/0x40\n"));
    CHECK(has(report(&fault, nullptr), "] RIP: 0010:0xffffffff80001234\n"));
}

// A fault on a function's first byte is that function's, not the one before (a return address's lookup, RIP less 1,
// would name the one before).
TEST(aFaultOnAFunctionsFirstByteNamesThatFunction) {
    static struct Symbol entries[4];
    static char names[64];
    struct SymbolTable symbols;
    symbolsInit(&symbols, entries, 4, names, sizeof(names));
    symbolsAdd(&symbols, 0xffffffff80001200, 0x34, SYMBOL_FUNCTION, "before", 6);
    symbolsAdd(&symbols, 0xffffffff80001234, 0x10, SYMBOL_FUNCTION, "faulting", 8);
    symbolsFinish(&symbols);
    struct ExceptionState fault = state(6, 0, 0);
    CHECK(has(report(&fault, &symbols), "] RIP: 0010:faulting+0x0/0x10\n"));
}

// 42 bytes before RIP, RIP's in angle brackets, 21 after.
TEST(theCodeLineShowsTheBytesAroundRip) {
    struct ExceptionState fault = state(6, 0, 0);
    const char *text = report(&fault, nullptr);
    CHECK(has(
        text,
        "] Code: 00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f 10 11 12 13 14 15 16 17 18 19 1a 1b 1c 1d " "1e " "1f " "20 " "21 22 23 " "24 25 26 " "27 28 29 " "<2a> 2b " "2c 2d 2e " "2f 30 31 " "32 33 34 " "35 36 37 " "38 39 3a " "3b 3c " "3d 3e 3f\n"));
    fault.code = nullptr;
    CHECK(has(report(&fault, nullptr), "] Code: Unable to access opcode bytes at 0xffffffff8000120a.\n"));
}

TEST(theRegistersPrintAsLinuxsShowRegs) {
    struct ExceptionState fault = state(6, 0, 0xffff888000000000);
    const char *text = report(&fault, nullptr);
    CHECK(has(text, "] RSP: 0018:ffffc90000003e58 EFLAGS: 00010246\n"));
    CHECK(has(text, "] RAX: 000000000000000a RBX: 000000000000000b RCX: 000000000000000c\n"));
    CHECK(has(text, "] RDX: 000000000000000d RSI: 0000000000000051 RDI: 00000000000000d1\n"));
    CHECK(has(text, "] RBP: ffffc90000003f00 R08: 0000000000000008 R09: 0000000000000009\n"));
    CHECK(has(text, "] R10: 0000000000000010 R11: 0000000000000011 R12: 0000000000000012\n"));
    CHECK(has(text, "] R13: 0000000000000013 R14: 0000000000000014 R15: 0000000000000015\n"));
    CHECK(has(text, "] FS:  0000000000000000(0000) GS:0000000000000000(0000) knlGS:0000000000000000\n"));
    CHECK(has(text, "] CS:  0010 DS: 0000 ES: 0000 CR0: 0000000080050033\n"));
    CHECK(has(text, "] CR2: ffff888000000000 CR3: 0000000001234000 CR4: 00000000003006b0\n"));
}

// A stack's guard page is the page below its bottom; the bottom itself and anything lower are not.
TEST(aGuardHitNamesItsStack) {
    const struct GuardedStack stacks[] = {
        {.name = "TASK", .bottom = 0xffffffff80101000, .top = 0xffffffff80105000},
        {.name = "#DF", .bottom = 0xffffc90000011000, .top = 0xffffc90000013000},
    };
    CHECK_EQUAL(exceptionGuardHit(stacks, 2, 0xffffffff80100ff8), &stacks[0]);
    CHECK_EQUAL(exceptionGuardHit(stacks, 2, 0xffffffff80100000), &stacks[0]);
    CHECK_EQUAL(exceptionGuardHit(stacks, 2, 0xffffc90000010000), &stacks[1]);
    CHECK(exceptionGuardHit(stacks, 2, 0xffffffff80101000) == nullptr);
    CHECK(exceptionGuardHit(stacks, 2, 0xffffffff800fffff) == nullptr);
    CHECK(exceptionGuardHit(stacks, 0, 0xffffffff80100ff8) == nullptr);
}

// Linux's handle_stack_overflow (arch/x86/kernel/traps.c): the stack named, then die("stack guard page"), no page
// fault's lines, whether a #DF (the CPU could not push the #PF's frame) or a #PF (a read of the guard page).
TEST(aGuardHitSaysWhichStackOverflowed) {
    static const struct GuardedStack task = {.name = "TASK", .bottom = 0xffffffff80101000, .top = 0xffffffff80105000};
    struct ExceptionState fault = state(8, 0, 0xffffffff80100ff8);
    fault.guardHit = &task;
    const char *text = report(&fault, nullptr);
    CHECK(has(
        text,
        "] BUG: TASK stack guard page was hit at ffffffff80100ff8 (stack is " "ffffffff80101000..ffffffff80105000)\n"));
    CHECK(has(text, "] Oops: stack guard page: 0000 [#1]\n"));
    CHECK(!has(text, "PANIC: double fault"));
    fault = state(14, 0x2, 0xffffffff80100ff8);
    fault.guardHit = &task;
    text = report(&fault, nullptr);
    CHECK(has(text, "] BUG: TASK stack guard page was hit at ffffffff80100ff8"));
    CHECK(has(text, "] Oops: stack guard page: 0000 [#1]\n"));
    CHECK(!has(text, "#PF"));
}

// Linux's exc_double_fault when no guard page was hit.
TEST(aDoubleFaultElsewhereSaysSo) {
    struct ExceptionState fault = state(8, 0, 0x1000);
    const char *text = report(&fault, nullptr);
    CHECK(has(text, "] PANIC: double fault, error_code: 0x0\n"));
    CHECK(has(text, "] Oops: double fault: 0000 [#1]\n"));
}

// A walk's bound on any core: the stack of the core's own that holds the frame pointer, from its bottom up to below
// its top; none for an address in no stack (a panic then walks nothing rather than reading past one).
TEST(theStackHoldingAnAddressIsFound) {
    static const struct GuardedStack stacks[] = {
        {.name = "TASK", .bottom = 0xffffffff80101000, .top = 0xffffffff80105000},
        {.name = "NMI", .bottom = 0xffffc90000011000, .top = 0xffffc90000013000},
    };
    CHECK_EQUAL(exceptionStackOf(stacks, 2, 0xffffffff80101000), &stacks[0]);
    CHECK_EQUAL(exceptionStackOf(stacks, 2, 0xffffffff80104ff8), &stacks[0]);
    CHECK_EQUAL(exceptionStackOf(stacks, 2, 0xffffc90000012000), &stacks[1]);
    CHECK(exceptionStackOf(stacks, 2, 0xffffffff80105000) == nullptr);
    CHECK(exceptionStackOf(stacks, 2, 0xffffffff80100ff8) == nullptr);
    CHECK(exceptionStackOf(stacks, 1, 0xffffc90000012000) == nullptr);
}
