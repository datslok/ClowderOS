#include "irq/user_fault.h"

#include "arch/paging.h"
#include "irq/exceptions.h"
#include "lib/format.h"

// Linux's per exception (traps.c): do_error_trap's signal, the debug and int3 traps', math_error's; 0 where none.
static const int SIGNALS[] = {
    [0] = SIGNAL_FPE,   [1] = SIGNAL_TRAP,  [3] = SIGNAL_TRAP,  [4] = SIGNAL_SEGV, [5] = SIGNAL_SEGV,
    [6] = SIGNAL_ILL,   [9] = SIGNAL_FPE,   [10] = SIGNAL_SEGV, [11] = SIGNAL_BUS, [12] = SIGNAL_BUS,
    [13] = SIGNAL_SEGV, [14] = SIGNAL_SEGV, [16] = SIGNAL_FPE,  [17] = SIGNAL_BUS, [19] = SIGNAL_FPE,
};

int userFaultSignal(unsigned vector) {
    if (vector < sizeof(SIGNALS) / sizeof(SIGNALS[0]) && SIGNALS[vector] != 0) {
        return SIGNALS[vector];
    }
    return SIGNAL_SEGV;
}

void userFaultLine(char *buffer, size_t size, const char *name, uint32_t id, const struct InterruptFrame *frame,
                   uint64_t cr2, unsigned core) {
    unsigned long long code = frame->errorCode;
    if (frame->vector == VECTOR_PAGE_FAULT) {
        // Linux's sanitize_error_code: past user space always a protection fault, so it never tells what is mapped.
        code |= cr2 >= USER_SPACE_END ? PAGE_FAULT_PROTECTION : 0;
        formatText(buffer, size, "%s[%u]: segfault at %llx ip %016llx sp %016llx error %llx likely on CPU %u", name, id,
                   (unsigned long long)cr2, (unsigned long long)frame->rip, (unsigned long long)frame->rsp, code, core);
        return;
    }
    const char *type = frame->vector == VECTOR_GENERAL_PROTECTION ? "" : "trap ";
    formatText(buffer, size, "%s[%u] %s%s ip:%llx sp:%llx error:%llx", name, id, type,
               exceptionName((unsigned)frame->vector), (unsigned long long)frame->rip, (unsigned long long)frame->rsp,
               code);
}
