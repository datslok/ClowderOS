#include "arch/syscall.h"
#include "lib/errno.h"
#include "syscall/syscall.h"

bool syscallRun(SyscallHandler *const handlers[SYSCALL_COUNT], struct InterruptFrame *frame, int64_t number) {
    uint64_t index = (uint64_t)number;
    if (index < SYSCALL_COUNT) {
        SyscallHandler *handler = handlers[indexNospec(index, SYSCALL_COUNT)];
        if (handler != nullptr) {
            frame->rax = (uint64_t)handler(frame);
            return true;
        }
        frame->rax = (uint64_t)-ENOSYS;
        return false;
    }
    if (number != -1) {
        frame->rax = (uint64_t)-ENOSYS;
    }
    return false;
}

const char *syscallName(int64_t number) {
    uint64_t index = (uint64_t)number;
    return index < SYSCALL_COUNT ? syscallNames[index] : nullptr;
}
