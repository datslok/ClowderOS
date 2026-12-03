#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"
#include "time/pm_timer.h"

#include <string.h>

// A PM timer moving by step every few reads, and optionally stepping back once at read backAt.
struct FakePmTimer {
    uint64_t value;
    uint64_t step;
    unsigned readsPerStep;
    unsigned reads;
    unsigned backAt;
    uint64_t backTo;
};

static uint64_t fakeRead(void *context) {
    struct FakePmTimer *timer = context;
    timer->reads++;
    if (timer->reads == timer->backAt) {
        timer->value = timer->backTo;
    } else if (timer->readsPerStep != 0 && timer->reads % timer->readsPerStep == 0) {
        timer->value = (timer->value + timer->step) & 0xffffff;
    }
    return timer->value;
}

static struct Collected logged;
static struct LogConsole console;

static int check(struct FakePmTimer *timer) {
    const struct ClockCounter counter = {
        .name = "acpi_pm", .read = fakeRead, .context = timer, .mask = 0xffffff, .hz = 3'579'545};
    logged = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &logged);
    int error = pmTimerCheck(&counter);
    logRemoveConsole(&kernelLog, &console);
    return error;
}

TEST(aPmTimerMovingForwardPasses) {
    struct FakePmTimer timer = {.value = 0x1000, .step = 1, .readsPerStep = 3};
    CHECK_EQUAL(check(&timer), 0);
    CHECK_EQUAL(logged.length, 0u);
}

// Below 0xfff a smaller value is the 24-bit wrap.
TEST(aPmTimerWrappingPasses) {
    struct FakePmTimer timer = {.value = 0xfffffe, .step = 1, .readsPerStep = 1};
    CHECK_EQUAL(check(&timer), 0);
}

TEST(aPmTimerSteppingBackIsRefused) {
    struct FakePmTimer timer = {.value = 0x5000, .step = 1, .readsPerStep = 2, .backAt = 6, .backTo = 0x4000};
    CHECK_EQUAL(check(&timer), -EINVAL);
    CHECK(strstr(logged.text, "] PM-Timer had inconsistent results: 0x5002, 0x4000 - aborting.\n") != nullptr);
}

// Linux's two spaces before the value.
TEST(aStillPmTimerIsRefused) {
    struct FakePmTimer timer = {.value = 0xffffff};
    CHECK_EQUAL(check(&timer), -ENODEV);
    CHECK(strstr(logged.text, "] PM-Timer failed consistency check  (0xffffff) - aborting.\n") != nullptr);
    CHECK_EQUAL(timer.reads, PM_TIMER_READS + 1);
}
