#include "find_thread_helpers.h"

struct Thread *findableThread;

struct Thread *threadFind(uint32_t id) {
    if (findableThread == nullptr || findableThread->id != id) {
        return nullptr;
    }
    threadGet(findableThread);
    return findableThread;
}
