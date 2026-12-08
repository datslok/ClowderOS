#include <stddef.h>
#include <string.h>

#include "arch/gdt.h"
#include "arch/idt.h"
#include "irq/exceptions.h"
#include "test.h"

// The SDM's 64-bit gate (figure 7-8): offset 15:0, the selector, the IST in byte 4, type 0xE (interrupt gate) with
// the DPL and present bit in byte 5, offset 31:16, offset 63:32.
TEST(aGateSplitsItsHandlersAddress) {
    struct IdtGate gate = idtGate(0xffffffff80123456, 0, 0);
    CHECK_EQUAL(gate.offsetLow, (uint16_t)0x3456);
    CHECK_EQUAL(gate.selector, SELECTOR_KERNEL_CODE);
    CHECK_EQUAL(gate.ist, (uint8_t)0);
    CHECK_EQUAL(gate.attributes, (uint8_t)0x8e);
    CHECK_EQUAL(gate.offsetMiddle, (uint16_t)0x8012);
    CHECK_EQUAL(gate.offsetHigh, (uint32_t)0xffffffff);
    CHECK_EQUAL(gate.reserved, (uint32_t)0);
}

TEST(aGateCarriesItsStackAndPrivilege) {
    struct IdtGate gate = idtGate(0xffffffff80000000, 2, 3);
    CHECK_EQUAL(gate.ist, (uint8_t)2);
    CHECK_EQUAL(gate.attributes, (uint8_t)0xee);
}

TEST(theGatesLieWhereTheSdmPutsThem) {
    CHECK_EQUAL(sizeof(struct IdtGate), (size_t)16);
    CHECK_EQUAL(offsetof(struct IdtGate, ist), (size_t)4);
    CHECK_EQUAL(offsetof(struct IdtGate, attributes), (size_t)5);
    CHECK_EQUAL(offsetof(struct IdtGate, offsetHigh), (size_t)8);
}

static struct IdtGate idt[IDT_VECTORS];

static uintptr_t gateTarget(const struct IdtGate *gate) {
    return (uintptr_t)gate->offsetLow | (uintptr_t)gate->offsetMiddle << 16 | (uintptr_t)gate->offsetHigh << 32;
}

// Every vector a present gate to its own stub, so no vector is a hole; user code may reach only int3 and into, as
// Linux's (vectors 3 and 4, DPL 3).
TEST(everyVectorGoesToItsStub) {
    uintptr_t stubs = 0xffffffff80100000;
    idtFill(idt, stubs);
    for (unsigned vector = 0; vector < IDT_VECTORS; vector++) {
        CHECK_EQUAL(gateTarget(&idt[vector]), stubs + vector * INTERRUPT_STUB_SIZE);
        uint8_t privilege = vector == 3 || vector == 4 ? 0xe0 : 0x80;
        CHECK_EQUAL(idt[vector].attributes, (uint8_t)(privilege | 0x0e));
    }
}

// A gate moved to another handler and stack, as the NMI's is once its stack exists: the same gate as idtGate builds,
// the rest of the table untouched.
TEST(aGateMovesToAnotherHandlerAndStack) {
    uintptr_t stubs = 0xffffffff80100000;
    idtFill(idt, stubs);
    idtSetGate(idt, 2, 0xffffffff80234567, 2);
    struct IdtGate expected = idtGate(0xffffffff80234567, 2, 0);
    CHECK_EQUAL(memcmp(&idt[2], &expected, sizeof(expected)), 0);
    CHECK_EQUAL(gateTarget(&idt[1]), stubs + 1 * INTERRUPT_STUB_SIZE);
    CHECK_EQUAL(gateTarget(&idt[3]), stubs + 3 * INTERRUPT_STUB_SIZE);
}

// The SDM's and APM's list: 8, 10-14, 17, 21, 29, 30; not Linux's mask, which leaves out 21 and 30.
TEST(theErrorCodeVectorsAreTheManuals) {
    const unsigned withCode[] = {8, 10, 11, 12, 13, 14, 17, 21, 29, 30};
    size_t next = 0;
    for (unsigned vector = 0; vector < IDT_VECTORS; vector++) {
        bool expected = next < sizeof(withCode) / sizeof(withCode[0]) && withCode[next] == vector;
        CHECK_EQUAL(exceptionHasErrorCode(vector), expected);
        next += expected ? 1 : 0;
    }
}

// The stubs' own machine code, assembled from interrupt_stubs.S into the tests too: a push $0 (6a 00) first exactly
// where the CPU pushes no error code, then the vector's push (6a imm8, or 68 imm32 from 128).
static void checkStubs(const char *stubs) {
    for (unsigned vector = 0; vector < IDT_VECTORS; vector++) {
        const unsigned char *stub = (const unsigned char *)stubs + vector * INTERRUPT_STUB_SIZE;
        bool fake = stub[0] == 0x6a && stub[1] == 0x00;
        CHECK_EQUAL(fake, !exceptionHasErrorCode(vector));
        const unsigned char *push = fake ? stub + 2 : stub;
        uint32_t pushed = 0;
        if (push[0] == 0x6a) {
            pushed = push[1];
        } else {
            REQUIRE_EQUAL(push[0], (unsigned char)0x68);
            memcpy(&pushed, push + 1, sizeof(pushed));
        }
        CHECK_EQUAL(pushed, (uint32_t)vector);
    }
}

TEST(eachStubPushesAFakeErrorCodeOnlyWhereTheCpuPushesNone) {
    checkStubs(interruptStubs);
    checkStubs(interruptStubsIsolated);
}

// The frame the stubs build: the registers in Linux's pt_regs order, then the vector, the error code and the CPU's
// five words; 176 bytes, so the stack stays 16-aligned for C.
TEST(theFrameIsLaidOutAsTheStubsPushIt) {
    CHECK_EQUAL(offsetof(struct InterruptFrame, r15), (size_t)0);
    CHECK_EQUAL(offsetof(struct InterruptFrame, rbp), (size_t)32);
    CHECK_EQUAL(offsetof(struct InterruptFrame, rdi), (size_t)112);
    CHECK_EQUAL(offsetof(struct InterruptFrame, vector), (size_t)120);
    CHECK_EQUAL(offsetof(struct InterruptFrame, errorCode), (size_t)128);
    CHECK_EQUAL(offsetof(struct InterruptFrame, rip), (size_t)136);
    CHECK_EQUAL(offsetof(struct InterruptFrame, ss), (size_t)168);
    CHECK_EQUAL(sizeof(struct InterruptFrame) % 16, (size_t)0);
}

// Linux's words where Linux has them (arch/x86/kernel/traps.c), the SDM's otherwise.
TEST(exceptionsHaveLinuxsNames) {
    CHECK_EQUAL(exceptionName(0), "divide error");
    CHECK_EQUAL(exceptionName(3), "int3");
    CHECK_EQUAL(exceptionName(6), "invalid opcode");
    CHECK_EQUAL(exceptionName(8), "double fault");
    CHECK_EQUAL(exceptionName(13), "general protection fault");
    CHECK_EQUAL(exceptionName(14), "page fault");
    CHECK_EQUAL(exceptionName(19), "simd exception");
    CHECK_EQUAL(exceptionName(21), "control protection fault");
    CHECK_EQUAL(exceptionName(22), "reserved exception");
    CHECK_EQUAL(exceptionName(32), "unexpected interrupt");
    CHECK_EQUAL(exceptionName(255), "unexpected interrupt");
}

// The IST's stacks are given to their gates only once they exist: idtFill leaves every gate on the stack it came in
// on, as a gate naming an empty IST slot would load RSP with 0.
TEST(gatesTakeTheirIstStacksLater) {
    idtFill(idt, 0xffffffff80100000);
    for (unsigned vector = 0; vector < IDT_VECTORS; vector++) {
        CHECK_EQUAL(idt[vector].ist, (uint8_t)0);
    }
    idtSetStack(idt, 8, IST_DOUBLE_FAULT);
    CHECK_EQUAL(idt[8].ist, (uint8_t)1);
    CHECK_EQUAL(gateTarget(&idt[8]), 0xffffffff80100000 + 8 * INTERRUPT_STUB_SIZE);
}

// To the isolated entries: the IST's stack and int3's privilege stay.
TEST(aMovedGateKeepsItsStackAndPrivilege) {
    idtFill(idt, 0xffffffff80100000);
    idtSetStack(idt, 8, IST_DOUBLE_FAULT);
    idtMoveGate(idt, 8, 0xffffffff80234560);
    idtMoveGate(idt, 3, 0xffffffff80234570);
    struct IdtGate doubleFault = idtGate(0xffffffff80234560, IST_DOUBLE_FAULT, 0);
    struct IdtGate breakpoint = idtGate(0xffffffff80234570, 0, 3);
    CHECK_EQUAL(memcmp(&idt[8], &doubleFault, sizeof(doubleFault)), 0);
    CHECK_EQUAL(memcmp(&idt[3], &breakpoint, sizeof(breakpoint)), 0);
}

// Linux's IST order (arch/x86/include/asm/page_64_types.h): #DF, NMI, #DB, #MC, as 1-4.
TEST(theIstSlotsAreLinuxs) {
    CHECK_EQUAL(IST_DOUBLE_FAULT, 1);
    CHECK_EQUAL(IST_NMI, 2);
    CHECK_EQUAL(IST_DEBUG, 3);
    CHECK_EQUAL(IST_MACHINE_CHECK, 4);
}
