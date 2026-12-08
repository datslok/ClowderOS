#include "proc/process.h"

void processStart(struct Process *process, struct Thread *thread) {
    refcountInit(&process->references, 1);
    process->id = thread->id;
    thread->process = process;
}

static void processPut(struct Process *process) {
    enum RefcountResult result = refcountPut(&process->references);
    if (result == REFCOUNT_LAST) {
        processFree(process);
    } else if (result != REFCOUNT_HELD) {
        processReferenceBroken(process, refcountProblem(result));
    }
}

void processExit(int exitCode) {
    struct Thread *thread = currentThread();
    struct Process *process = thread->process;
    thread->exitCode = exitCode;
    thread->process = nullptr;
    processPut(process);
    threadExit();
}
