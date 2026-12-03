#include "time/pm_timer.h"

#include "lib/errno.h"
#include "log/log.h"

int pmTimerCheck(const struct ClockCounter *pmTimer) {
    for (unsigned round = 0; round < PM_TIMER_ROUNDS; round++) {
        uint64_t first = pmTimer->read(pmTimer->context);
        unsigned read = 0;
        for (; read < PM_TIMER_READS; read++) {
            uint64_t next = pmTimer->read(pmTimer->context);
            if (next == first) {
                continue;
            }
            if (next > first || next < PM_TIMER_WRAP_SLACK) {
                break;
            }
            logInfo("PM-Timer had inconsistent results: %#llx, %#llx - aborting.", (unsigned long long)first,
                    (unsigned long long)next);
            return -EINVAL;
        }
        if (read == PM_TIMER_READS) {
            logInfo("PM-Timer failed consistency check  (%#llx) - aborting.", (unsigned long long)first);
            return -ENODEV;
        }
    }
    return 0;
}
