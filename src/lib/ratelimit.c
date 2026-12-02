#include "lib/ratelimit.h"

bool rateLimitAllows(struct RateLimit *limit, uint64_t now_ns, unsigned *suppressed) {
    if (limit->interval_ns == 0 || limit->burst == 0) {
        return limit->interval_ns == 0;
    }
    if (!limit->started) {
        limit->started = true;
        limit->begin_ns = now_ns;
    }
    if (now_ns - limit->begin_ns > limit->interval_ns) {
        if (limit->missed != 0) {
            *suppressed = limit->missed;
            limit->missed = 0;
        }
        limit->begin_ns = now_ns;
        limit->printed = 0;
    }
    if (limit->printed < limit->burst) {
        limit->printed++;
        return true;
    }
    limit->missed++;
    return false;
}
