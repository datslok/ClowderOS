// The syscall instruction's entry and the two ways back to user mode, as Linux's entry_SYSCALL_64 and
// do_syscall_64 (docs/research/USER_MODE.md). The entry builds the same frame the interrupt stubs do (struct
// InterruptFrame), so everything returning to user mode reads one layout; the syscall's number sits where an
// exception's error code does (Linux's orig_ax), its vector slot SYSCALL_FRAME_VECTOR. Read by syscall_entry.S too,
// so its C parts are hidden from the assembler.
#pragma once

// The user segments' selectors (arch/gdt.h, checked there), the frame's vector for a system call, never a real one,
// and Linux's ENOSYS.
#define SYSCALL_USER_CODE 0x33
#define SYSCALL_USER_DATA 0x2b
#define SYSCALL_KERNEL_DATA 0x18
#define SYSCALL_FRAME_VECTOR 0xffffffffffffffff
#define SYSCALL_ENOSYS 38
// IA32_SPEC_CTRL's IBRS bit, SPEC_CTRL_IBRS in C.
#define IBRS_ON 1
// The TSS's RSP0, RSP1 and RSP2 in a core's tables (arch/gdt.h). No code runs in ring 1 or 2, so RSP1 and RSP2 are
// the isolated entries' words in the doorway: CR3_KEEP_TLB where the CPU has PCID, and the user's stack pointer.
#define CORE_TABLES_RSP0 132
#define CORE_TABLES_RSP1 140
#define CORE_TABLES_RSP2 148

#ifndef __ASSEMBLER__

#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/idt.h"
#include "arch/interrupt_flag.h"
#include "arch/paging.h"

#include "lib/errno.h"

#include <stddef.h>
#include <stdint.h>

static_assert(SYSCALL_USER_CODE == SELECTOR_USER_CODE && SYSCALL_USER_DATA == SELECTOR_USER_DATA);
static_assert(SYSCALL_KERNEL_DATA == SELECTOR_KERNEL_DATA);
static_assert(SYSCALL_ENOSYS == ENOSYS);
static_assert(CORE_TABLES_RSP0 == offsetof(struct CpuTables, tss) + offsetof(struct Tss, rsp));
static_assert(CORE_TABLES_RSP1 == CORE_TABLES_RSP0 + sizeof(uint64_t));
static_assert(CORE_TABLES_RSP2 == CORE_TABLES_RSP0 + 2 * sizeof(uint64_t));

// Linux's syscall mask (idt_syscall_init): every flag that could steer the kernel cleared on entry, "as much as
// possible to minimize user space-kernel interference". Interrupts off until the entry has its stack; AC off, so SMAP
// guards the kernel from its first instruction.
static constexpr uint64_t SYSCALL_FLAGS_MASK =
    CPU_FLAGS_CARRY | CPU_FLAGS_PARITY | CPU_FLAGS_ADJUST | CPU_FLAGS_ZERO | CPU_FLAGS_SIGN | CPU_FLAGS_TRAP |
    CPU_FLAGS_INTERRUPTS | CPU_FLAGS_DIRECTION | CPU_FLAGS_OVERFLOW | CPU_FLAGS_IOPL | CPU_FLAGS_NESTED_TASK |
    CPU_FLAGS_RESUME | CPU_FLAGS_ALIGNMENT_CHECK | CPU_FLAGS_ID;

// STAR: the kernel's code at bits 32-47, syscall loading CS from it and SS 8 past; at bits 48-63 the base sysret
// takes CS 16 past (0x33) and SS 8 past (0x2b), Linux's __USER32_CS. That is why user data sits between the two
// user codes in the GDT.
static constexpr uint64_t SYSCALL_STAR = (uint64_t)SELECTOR_USER32_CODE << 48 | (uint64_t)SELECTOR_KERNEL_CODE << 32;
static_assert(SELECTOR_USER32_CODE + 16 == SELECTOR_USER_CODE && SELECTOR_USER32_CODE + 8 == SELECTOR_USER_DATA);

// A new user thread's flags, Linux's start_thread: interrupts on, the bit that always reads 1.
static constexpr uint64_t USER_START_FLAGS = CPU_FLAGS_INTERRUPTS | CPU_FLAGS_FIXED;

// Linux's array_index_nospec: index when below size, else 0, with no branch a mispredicting CPU could run past, so a
// table is never read out of bounds even speculatively. cmp and sbb make the mask from the carry (Linux's x86
// array_index_mask_nospec).
static inline uint64_t indexNospec(uint64_t index, uint64_t size) {
    uint64_t mask;
    __asm__("cmp %2, %1\n\tsbb %0, %0" : "=r"(mask) : "r"(index), "r"(size) : "cc");
    return index & mask;
}

// Linux's checks before sysret (do_syscall_64), else iret: RCX and R11 hold RIP and RFLAGS, as sysret restores from
// them; CS and SS are STAR's; RIP is below USER_SPACE_END, as Intel's sysret to a non-canonical address faults in
// the kernel on the user's stack; neither RF nor TF is set, as sysret cannot restore RF and TF would trap at once.
static inline bool syscallCanSysret(const struct InterruptFrame *frame) {
    return frame->rcx == frame->rip && frame->r11 == frame->rflags && frame->cs == SELECTOR_USER_CODE &&
           frame->ss == SELECTOR_USER_DATA && frame->rip < USER_SPACE_END &&
           (frame->rflags & (CPU_FLAGS_RESUME | CPU_FLAGS_TRAP)) == 0;
}

// A new user thread's frame, Linux's start_thread: at rip with its stack at rsp, every register zero.
static inline struct InterruptFrame syscallUserFrame(uint64_t rip, uint64_t rsp) {
    return (struct InterruptFrame){
        .vector = SYSCALL_FRAME_VECTOR,
        .rip = rip,
        .cs = SELECTOR_USER_CODE,
        .rflags = USER_START_FLAGS,
        .rsp = rsp,
        .ss = SELECTOR_USER_DATA,
    };
}

// What the entry calls with interrupts off on the thread's stack, the frame built and the registers cleared, number
// the call's number as Linux reads it (an int, sign-extended); true to return by sysret, false by iret. Defined by
// syscall/, the layer with the calls.
bool syscallDispatch(struct InterruptFrame *frame, int64_t number);

// Linux's enter_from_user_mode, called first by an interrupt or exception from user mode, interrupts off:
// syscallDispatch does the same itself. Not by an NMI, whose time stays the program's. Defined by syscall/ too.
void syscallEnterFromUser(void);

// Linux's exit_to_user_mode_loop, the work before any return to user mode, by a call or an interrupt: interrupts off
// on entry and return. Defined by syscall/ too.
void syscallExitToUser(struct InterruptFrame *frame);

// IBRS at entry and exit, read by the entries' assembly where it is patched in (arch/asm.h's IBRS_ENTER): the register
// written, IA32_SPEC_CTRL, or on QEMU, which lacks it, test-ibrs's stand-in; and this core's value of it in the kernel,
// Linux's x86_spec_ctrl_current, its IBRS bit cleared for user mode.
extern uint32_t ibrsRegister;
void ibrsSetCoreValue(uint64_t value);
uint64_t ibrsCoreValue(void);

// Read by the entries' assembly: every core's IST stacks hold its GS base (IST_GS_BASE_SLOT), so an NMI, #DB, #MC or
// #DF from the kernel saves GS's base, sets the core's and puts it back after, as Linux's paranoid_entry: it may come
// while the user's is loaded. Before, no user GS exists. Set by the boot core's IST setup.
extern bool entryIstGs;
void entryIstHoldsGs(void);

// Page-table isolation: from now on user mode is left and entered by the entries that switch tables
// (arch/entry_isolated.S). This core's syscall MSR is moved to them, other cores' set so as they start. Once its TSS's
// RSP0 is its entry stack and the interrupt table's gates are the isolated ones.
extern bool entryIsolated;
void entryIsolate(void);

// The core's syscall MSRs, Linux's syscall_init: EFER's syscall bit, STAR, the 64-bit entry, the mask; on CPUs
// other than Intel's the 32-bit entry, answering -ENOSYS until 32-bit programs run (Intel has no 32-bit syscall);
// sysenter's code segment 0, so a 32-bit program's sysenter faults. tss is this core's, whose RSP0 each switch writes.
void syscallStartCore(struct Tss *tss, bool intel);

// The top of the stack this core enters the kernel on from user mode, by syscall or (RSP0) an interrupt: the next
// thread's, at each switch. With isolation RSP0 stays the entry stack, from which the entry goes on to this one.
void syscallSetStack(uintptr_t top);

// Leaves the kernel for user mode by iret through frame, which lies at the top of the running thread's stack, as an
// entry builds it; interrupts off, all work before the return done.
[[noreturn]] void syscallReturnToUser(struct InterruptFrame *frame);

// syscallReturnToUser's two ways out, and the entries the MSRs point at (syscall_entry.S).
[[noreturn]] void entryReturnToUser(struct InterruptFrame *frame);
[[noreturn]] void entryReturnToUserIsolated(struct InterruptFrame *frame);
extern const char syscallEntry[];
extern const char syscallEntryIsolated[];
extern const char syscallEntry32[];
// The isolated sysret exit's last instructions, run on the program's table.
extern const char syscallExitSwitched[];
extern const char syscallExitSwitchedEnd[];

#endif
