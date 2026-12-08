#include "proc/process.h"

void processStart(struct Process *process, struct Thread *thread) {
    refcountInit(&process->references, 1);
    process->id = thread->id;
    limitsStart(&process->limits);
    thread->process = process;
}

void processPut(struct Process *process) {
    enum RefcountResult result = refcountPut(&process->references);
    if (result == REFCOUNT_LAST) {
        processFree(process);
    } else if (result != REFCOUNT_HELD) {
        processReferenceBroken(process, refcountProblem(result));
    }
}

void processExit(int exitCode) {
    currentThread()->exitCode = exitCode;
    threadExit();
}

struct ResourceLimit processLimit(enum LimitedResource resource) {
    const struct Process *process = currentThread()->process;
    return process != nullptr ? limitsRead(&process->limits, resource) : limitsDefault(resource);
}
