// Windows' threads behind tests/thread_helpers.h; windows.h stays in this one file.
#include "thread_helpers.h"

#include <stdlib.h>
#include <windows.h>

struct TestThread {
    HANDLE handle;
    void (*run)(void *argument);
    void *argument;
};

static DWORD WINAPI threadMain(LPVOID parameter) {
    struct TestThread *thread = parameter;
    thread->run(thread->argument);
    return 0;
}

struct TestThread *testThreadStart(void (*run)(void *argument), void *argument) {
    struct TestThread *thread = malloc(sizeof(*thread));
    if (thread == nullptr) {
        return nullptr;
    }
    *thread = (struct TestThread){.run = run, .argument = argument};
    thread->handle = CreateThread(nullptr, 0, threadMain, thread, 0, nullptr);
    if (thread->handle == nullptr) {
        free(thread);
        return nullptr;
    }
    return thread;
}

bool testThreadJoin(struct TestThread *thread) {
    // A thread stuck past this is left running: it may still use what it was given.
    if (WaitForSingleObject(thread->handle, TEST_WAIT_LIMIT_MS) != WAIT_OBJECT_0) {
        return false;
    }
    CloseHandle(thread->handle);
    free(thread);
    return true;
}

uint64_t testThreadNow_ms(void) {
    return GetTickCount64();
}

void testThreadYield(void) {
    SwitchToThread();
}
