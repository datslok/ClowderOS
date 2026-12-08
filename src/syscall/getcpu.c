#include "arch/per_core.h"
#include "arch/user_access.h"
#include "lib/errno.h"
#include "syscall/handlers.h"

static bool tell(uint64_t to, uint32_t value) {
    return to == 0 || copyToUser(to, &value, sizeof(value)) == 0;
}

// getcpu(2), Linux's kernel/sys.c: one bad pointer does not keep the other from being written. The node is 0, as the
// kernel knows one. The third argument is unused since Linux 2.6.24.
int64_t sysGetcpu(struct InterruptFrame *frame) {
    bool coreTold = tell(syscallArgument(frame, 0), thisCoreNumber());
    bool nodeTold = tell(syscallArgument(frame, 1), 0);
    return coreTold && nodeTold ? 0 : -EFAULT;
}
