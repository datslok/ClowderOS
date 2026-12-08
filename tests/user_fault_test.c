// A fault in user code (irq/user_fault.h): Linux's signal for each exception (arch/x86/kernel/traps.c's do_error_trap
// and friends, fault.c for #PF) and the line it logs for an unhandled one (traps.c's show_signal, fault.c's
// show_signal_msg).
#include "arch/paging.h"
#include "irq/user_fault.h"
#include "test.h"

#include <string.h>

// Linux's signal numbers on x86-64 (signal(7)).
TEST(eachExceptionGivesLinuxsSignal) {
    CHECK_EQUAL(userFaultSignal(0), 8);
    CHECK_EQUAL(userFaultSignal(1), 5);
    CHECK_EQUAL(userFaultSignal(3), 5);
    CHECK_EQUAL(userFaultSignal(4), 11);
    CHECK_EQUAL(userFaultSignal(5), 11);
    CHECK_EQUAL(userFaultSignal(6), 4);
    CHECK_EQUAL(userFaultSignal(7), 11);
    CHECK_EQUAL(userFaultSignal(9), 8);
    CHECK_EQUAL(userFaultSignal(10), 11);
    CHECK_EQUAL(userFaultSignal(11), 7);
    CHECK_EQUAL(userFaultSignal(12), 7);
    CHECK_EQUAL(userFaultSignal(13), 11);
    CHECK_EQUAL(userFaultSignal(14), 11);
    CHECK_EQUAL(userFaultSignal(16), 8);
    CHECK_EQUAL(userFaultSignal(17), 7);
    CHECK_EQUAL(userFaultSignal(19), 8);
    CHECK_EQUAL(userFaultSignal(21), 11);
    // The CPU's reserved vectors, and any other: SIGSEGV, as Linux's die() kills the task.
    CHECK_EQUAL(userFaultSignal(15), 11);
    CHECK_EQUAL(userFaultSignal(31), 11);
}

// Linux's show_signal_msg: the address, RIP and RSP as %px (16 digits), the error code, the core.
TEST(aPageFaultLogsLinuxsSegfaultLine) {
    struct InterruptFrame frame = {.vector = 14, .errorCode = 5, .rip = 0x401004, .rsp = 0x7ffffffff000};
    char line[160];
    userFaultLine(line, sizeof(line), "t", 4194303, &frame, 0xffff800000000000, 1);
    const char *wanted =
        "t[4194303]: segfault at ffff800000000000 ip 0000000000401004 sp 00007ffffffff000 error 5 likely on CPU 1";
    CHECK_EQUAL((const char *)line, wanted);
}

// Linux's sanitize_error_code: a kernel address not mapped, as none is with page-table isolation, looks as one that is;
// a user address keeps the CPU's code.
TEST(aSegfaultHidesWhatTheKernelMaps) {
    struct InterruptFrame frame = {.vector = 14, .errorCode = 4};
    char line[160];
    userFaultLine(line, sizeof(line), "t", 1, &frame, USER_SPACE_END, 0);
    CHECK(strstr(line, " error 5 ") != nullptr);
    userFaultLine(line, sizeof(line), "t", 1, &frame, USER_SPACE_END - 1, 0);
    CHECK(strstr(line, " error 4 ") != nullptr);
}

// Linux's show_signal: "trap " and the exception's name for do_trap's, none for a general protection fault.
TEST(otherFaultsLogLinuxsTrapLine) {
    struct InterruptFrame frame = {.vector = 6, .rip = 0x401004, .rsp = 0x7fffffffeff8};
    char line[160];
    userFaultLine(line, sizeof(line), "test-user", 7, &frame, 0, 0);
    CHECK_EQUAL((const char *)line, "test-user[7] trap invalid opcode ip:401004 sp:7fffffffeff8 error:0");
    frame.vector = 13;
    userFaultLine(line, sizeof(line), "test-user", 7, &frame, 0, 0);
    CHECK_EQUAL((const char *)line, "test-user[7] general protection fault ip:401004 sp:7fffffffeff8 error:0");
    frame.vector = 0;
    userFaultLine(line, sizeof(line), "t", 1, &frame, 0, 0);
    CHECK_EQUAL((const char *)line, "t[1] trap divide error ip:401004 sp:7fffffffeff8 error:0");
}

// Cut to the buffer, never past it.
TEST(theLineFitsItsBuffer) {
    struct InterruptFrame frame = {.vector = 13};
    char line[12];
    memset(line, 'x', sizeof(line));
    userFaultLine(line, 10, "test-user", 7, &frame, 0, 0);
    CHECK_EQUAL(strlen(line), 9u);
    CHECK_EQUAL(line[11], 'x');
}
