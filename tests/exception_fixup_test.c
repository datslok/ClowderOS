// A kernel fault at an instruction the exception table names (irq/exceptions.h's exceptionsFixup): Linux's
// fixup_exception from its page fault and #GP handlers, and the checks of do_user_addr_fault that refuse it first.
#include "arch/cpu.h"
#include "arch/syscall.h"
#include "arch/user_access.h"
#include "irq/exceptions.h"
#include "test.h"

// The copy's instruction and its fixup, in a stand-in for the kernel's code; the table static, near it (as
// extable_test.c's).
static char code[64];
static struct ExceptionTableEntry table[1];

static constexpr size_t COPY = 8;
static constexpr size_t FIXUP = 10;
static constexpr uint64_t USER_ADDRESS = 0x600000;
static constexpr uint64_t KERNEL_CODE = 0x08;

static void setTable(void) {
    table[0].instruction = (int32_t)((intptr_t)&code[COPY] - (intptr_t)&table[0].instruction);
    table[0].fixup = (int32_t)((intptr_t)&code[FIXUP] - (intptr_t)&table[0].fixup);
    exceptionsSetFixups(table, 1);
}

// A not-present page read by the kernel at the copy, with AC set as STAC leaves it.
static struct InterruptFrame copyFault(void) {
    return (struct InterruptFrame){
        .vector = VECTOR_PAGE_FAULT,
        .errorCode = 0,
        .rip = (uint64_t)(uintptr_t)&code[COPY],
        .cs = KERNEL_CODE,
        .rflags = CPU_FLAGS_ALIGNMENT_CHECK,
    };
}

TEST(aPageFaultInTheCopyGoesOnAtItsFixup) {
    setTable();
    userAccessSmap = true;
    struct InterruptFrame frame = copyFault();
    CHECK(exceptionsFixup(&frame, USER_ADDRESS));
    CHECK_EQUAL(frame.rip, (uint64_t)(uintptr_t)&code[FIXUP]);
    // Without SMAP, AC means nothing and is not asked for.
    userAccessSmap = false;
    frame = copyFault();
    frame.rflags = 0;
    CHECK(exceptionsFixup(&frame, USER_ADDRESS));
}

// A #GP there too (a non-canonical address, which the range check keeps out of copies today).
TEST(aGeneralProtectionFaultInTheCopyGoesOnAtItsFixup) {
    setTable();
    struct InterruptFrame frame = copyFault();
    frame.vector = VECTOR_GENERAL_PROTECTION;
    CHECK(exceptionsFixup(&frame, 0));
    CHECK_EQUAL(frame.rip, (uint64_t)(uintptr_t)&code[FIXUP]);
}

// Elsewhere in the kernel, a fault is an oops: RIP left as it was.
TEST(aFaultAtAnInstructionNotInTheTableIsNotFixed) {
    setTable();
    struct InterruptFrame frame = copyFault();
    frame.rip = (uint64_t)(uintptr_t)&code[COPY + 1];
    CHECK(!exceptionsFixup(&frame, USER_ADDRESS));
    CHECK_EQUAL(frame.rip, (uint64_t)(uintptr_t)&code[COPY + 1]);
}

// SMAP on, AC clear: the kernel touched user memory without STAC, Linux's oops with "No extable entry here".
TEST(aUserPageTouchedWithoutStacIsNotFixed) {
    setTable();
    userAccessSmap = true;
    struct InterruptFrame frame = copyFault();
    frame.rflags = 0;
    CHECK(!exceptionsFixup(&frame, USER_ADDRESS));
    // A kernel address faulting there is fixed whatever AC holds, as Linux's do_kern_addr_fault.
    CHECK(exceptionsFixup(&frame, 0xffff800000000000));
    userAccessSmap = false;
}

// Linux's pgtable_bad: a reserved bit in a page table is the kernel's own corruption.
TEST(aReservedBitFaultIsNotFixed) {
    setTable();
    struct InterruptFrame frame = copyFault();
    frame.errorCode = 1 << 3 | 1;
    CHECK(!exceptionsFixup(&frame, USER_ADDRESS));
}

// Faults from user mode are the user fault hook's, and other exceptions are never fixed here.
TEST(userModeFaultsAndOtherVectorsAreNotFixed) {
    setTable();
    struct InterruptFrame frame = copyFault();
    frame.cs = 0x33;
    CHECK(!exceptionsFixup(&frame, USER_ADDRESS));
    frame = copyFault();
    frame.vector = 6;
    CHECK(!exceptionsFixup(&frame, USER_ADDRESS));
}

// The page fault handler the tests set: the calls and what it answers.
static unsigned pageFaultCalls;
static bool pageFaultAnswer;

static bool countPageFault(struct InterruptFrame *frame, uint64_t cr2) {
    (void)frame;
    (void)cr2;
    pageFaultCalls++;
    return pageFaultAnswer;
}

static bool pageFaultSeen(struct InterruptFrame frame, uint64_t cr2, bool answer) {
    exceptionsSetPageFault(countPageFault);
    pageFaultCalls = 0;
    pageFaultAnswer = answer;
    bool dealt = exceptionsPageFault(&frame, cr2);
    exceptionsSetPageFault(nullptr);
    return dealt;
}

// do_user_addr_fault: user code's fault and a copy's go to the handler, which says whether it dealt with them.
TEST(aPageFaultAtAUserAddressGoesToTheHandler) {
    userAccessSmap = true;
    struct InterruptFrame frame = copyFault();
    CHECK(pageFaultSeen(frame, USER_ADDRESS, true));
    CHECK_EQUAL(pageFaultCalls, 1u);
    frame.cs = 0x33;
    frame.errorCode = 1 << 2;
    frame.rflags = 0;
    CHECK(pageFaultSeen(frame, USER_ADDRESS, true));
    CHECK_EQUAL(pageFaultCalls, 1u);
    CHECK(!pageFaultSeen(frame, USER_ADDRESS, false));
    CHECK_EQUAL(pageFaultCalls, 1u);
    userAccessSmap = false;
}

// Never a kernel address, another vector, a reserved bit, or SMAP's refusal: those go on to the oops checks.
TEST(onlyAFixablePageFaultAtAUserAddressGoesToTheHandler) {
    userAccessSmap = true;
    struct InterruptFrame frame = copyFault();
    CHECK(!pageFaultSeen(frame, 0xffff800000000000, true));
    CHECK_EQUAL(pageFaultCalls, 0u);
    frame.vector = VECTOR_GENERAL_PROTECTION;
    CHECK(!pageFaultSeen(frame, USER_ADDRESS, true));
    CHECK_EQUAL(pageFaultCalls, 0u);
    frame = copyFault();
    frame.errorCode = 1 << 3 | 1;
    CHECK(!pageFaultSeen(frame, USER_ADDRESS, true));
    CHECK_EQUAL(pageFaultCalls, 0u);
    frame = copyFault();
    frame.rflags = 0;
    CHECK(!pageFaultSeen(frame, USER_ADDRESS, true));
    CHECK_EQUAL(pageFaultCalls, 0u);
    // Without a handler, nothing is dealt with.
    frame = copyFault();
    CHECK(!exceptionsPageFault(&frame, USER_ADDRESS));
    userAccessSmap = false;
}
