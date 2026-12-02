#include "fake_pic.h"
#include "irq/pic8259.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

#include <string.h>

TEST(picMovesBothChipsOffTheExceptions) {
    fakePicReset(true);
    CHECK(pic8259Silence(true));
    CHECK_EQUAL(fakePic.master.initializations, 1u);
    CHECK_EQUAL(fakePic.slave.initializations, 1u);
    CHECK_EQUAL(fakePic.master.vectorBase, 0x30);
    CHECK_EQUAL(fakePic.slave.vectorBase, 0x38);
}

// Linux's init_8259A: the slave on the master's line 2, both in 8086 mode.
TEST(picCascadesTheSlaveOnLineTwo) {
    fakePicReset(true);
    pic8259Silence(true);
    CHECK_EQUAL(fakePic.master.cascade, 1u << 2);
    CHECK_EQUAL(fakePic.slave.cascade, 2);
    CHECK_EQUAL(fakePic.master.icw4, 1);
    CHECK_EQUAL(fakePic.slave.icw4, 1);
}

// An ICW1 clears a chip's mask, so the masks must come after.
TEST(picMasksEveryLineAfterwards) {
    fakePicReset(true);
    pic8259Silence(true);
    CHECK_EQUAL(fakePic.master.mask, 0xff);
    CHECK_EQUAL(fakePic.slave.mask, 0xff);
}

// Two microseconds after each initialization word and a hundred at the end, as Linux.
TEST(picWaitsAsLinuxWaits) {
    fakePicReset(true);
    pic8259Silence(true);
    CHECK_EQUAL(fakePic.delays, 8u * 2 + 100);
}

TEST(picProbesWhenTheMadtDoesNotSay) {
    fakePicReset(true);
    CHECK(pic8259Silence(false));
    CHECK_EQUAL(fakePic.master.mask, 0xff);
}

static struct Collected logged;
static struct LogConsole console;

TEST(picSaysSoWhenNoneAnswers) {
    fakePicReset(false);
    logged = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &logged);
    bool found = pic8259Silence(false);
    logRemoveConsole(&kernelLog, &console);
    CHECK(!found);
    CHECK(strstr(logged.text, "] Using NULL legacy PIC\n") != nullptr);
    CHECK_EQUAL(fakePic.delays, 0u);
}
