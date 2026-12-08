#include "init/safe_return_test.h"

#include "arch/interrupt_flag.h"
#include "arch/safe_return.h"
#include "arch/zen2_return.h"
#include "irq/apic.h"
#include "irq/nmi.h"
#include "irq/vectors.h"
#include "log/log.h"
#include "log/panic.h"

// The safe return's instructions: the lea, with the thunk's return address on top of the stack, and the ret.
static const struct {
    const char *name;
    uint64_t offset;
    uint64_t extraStack;
} INSTRUCTIONS[] = {
    {.name = "lea", .offset = 0, .extraStack = 8},
    {.name = "ret", .offset = SAFE_RETURN_RET, .extraStack = 0},
};

// An IRET to target, as if a return to the line after it had got that far: an interrupt (with flags turning them on)
// or NMI already waiting is taken there, before target's instruction runs. Gives the address returned to.
static uint64_t returnFrom(uint64_t target, uint64_t extraStack, uint64_t flags) {
    uint64_t back;
    uint64_t stack;
    uint64_t scratch;
    // clang-format off
    __asm__ volatile("leaq 1f(%%rip), %[back]\n\t"
                     "pushq %[back]\n\t"
                     "subq %[extra], %%rsp\n\t"
                     "movq %%rsp, %[stack]\n\t"
                     "movl %%ss, %k[scratch]\n\t"
                     "pushq %[scratch]\n\t"
                     "pushq %[stack]\n\t"
                     "pushfq\n\t"
                     "orq %[flags], (%%rsp)\n\t"
                     "movl %%cs, %k[scratch]\n\t"
                     "pushq %[scratch]\n\t"
                     "pushq %[target]\n\t"
                     "iretq\n"
                     "1:"
                     : [back] "=&r"(back), [stack] "=&r"(stack), [scratch] "=&r"(scratch)
                     : [target] "r"(target), [extra] "r"(extraStack), [flags] "r"(flags)
                     : "memory", "cc");
    // clang-format on
    return back;
}

static volatile uint64_t interruptRip;

static void takeInterrupt(struct InterruptFrame *frame) {
    interruptRip = frame->rip;
    apicEoi();
}

// The NMI to come: where it is put, and what the CPU's own frame said once the entry had seen to it.
static volatile uint64_t nmiTarget;
static volatile uint64_t nmiExtraStack;
static volatile uint64_t nmiBack;
static volatile uint64_t nmiRip;
static volatile unsigned nmiRuns;

// The words from the iret frame, which lies just above the frame C is given, to the CPU's own, where a nested NMI's is
// written (interrupt_stubs.S): the iret frame's five, the flag, RDX.
static constexpr size_t CPU_FRAME_WORDS = 7;

// The first run sends another, which waits, as NMIs are blocked until the IRET. It comes nested, at the target, and
// makes the handler run again.
static int takeNmi(enum NmiType, struct InterruptFrame *frame) {
    if (nmiRuns >= 2) {
        return NMI_DONE;
    }
    if (++nmiRuns == 1) {
        apicSendNmi(apicCoreId());
        nmiBack = returnFrom(nmiTarget, nmiExtraStack, 0);
        nmiRip = ((const volatile uint64_t *)(frame + 1))[CPU_FRAME_WORDS];
    }
    return NMI_HANDLED;
}

static void checkFinished(const char *what, const char *instruction, uint64_t rip, uint64_t back) {
    if (rip != back) {
        panic("test-safe-return: FAIL: %s at the %s left RIP at %llx, not %llx", what, instruction,
              (unsigned long long)rip, (unsigned long long)back);
    }
}

void safeReturnTest(enum ReturnForm form, uint64_t stretch) {
    if (form != RETURN_SAFE_ZEN2 && form != RETURN_SAFE_ZEN4) {
        panic("test-safe-return: FAIL: no safe return on this CPU");
    }
    uint64_t sequence = form == RETURN_SAFE_ZEN2 ? (uint64_t)zen2SafeReturn : stretch + SAFE_RETURN_AT;
    static struct NmiAction action = {.handler = takeNmi, .name = "safeReturnTest"};
    nmiRuns = 2;
    nmiRegister(&nmiHandlers, NMI_LOCAL, &action, true);
    irqSetHandler(VECTOR_IRQ_WORK, takeInterrupt);
    for (size_t index = 0; index < sizeof(INSTRUCTIONS) / sizeof(INSTRUCTIONS[0]); index++) {
        const char *name = INSTRUCTIONS[index].name;
        uint64_t target = sequence + INSTRUCTIONS[index].offset;
        interruptRip = 0;
        apicSelfIpi(VECTOR_IRQ_WORK);
        uint64_t back = returnFrom(target, INSTRUCTIONS[index].extraStack, CPU_FLAGS_INTERRUPTS);
        cpuInterruptsOff();
        checkFinished("an interrupt", name, interruptRip, back);
        nmiTarget = target;
        nmiExtraStack = INSTRUCTIONS[index].extraStack;
        nmiRuns = 0;
        apicSendNmi(apicCoreId());
        for (unsigned poll = 0; poll < IRQ_WAIT_POLLS && nmiRuns < 2; poll++) {
            cpuRelax();
        }
        if (nmiRuns != 2) {
            panic("test-safe-return: FAIL: %u NMIs of 2 at the %s", nmiRuns, name);
        }
        checkFinished("an NMI", name, nmiRip, nmiBack);
    }
    irqSetHandler(VECTOR_IRQ_WORK, nullptr);
    logInfo("test-safe-return: an interrupt and an NMI at each of its instructions, each return finished");
}
