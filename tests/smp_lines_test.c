#include "log/log.h"
#include "log_helpers.h"
#include "smp/cores.h"
#include "test.h"

#include <string.h>

static struct Collected collected;
static struct LogConsole console;

// The kernel's log, its lines from now on collected; the last test's console taken away first.
static struct Log *startLog(void) {
    logRemoveConsole(&kernelLog, &console);
    collected = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &collected);
    return &kernelLog;
}

static bool logged(const char *line) {
    return strstr(collected.text, line) != nullptr;
}

// Linux's announce_cpu: the node's width from the node count, the CPUs' from num_possible_cpus, the boot CPU's place
// left blank; then smp_init's count.
TEST(theBringUpIsLoggedAsLinux) {
    struct Log *log = startLog();
    const unsigned online[] = {1, 2, 3};
    smpLogBroughtUp(log, 4, online, 3);
    CHECK(logged("] smpboot: x86: Booting SMP configuration:\n"));
    CHECK(logged(".... node  #0, CPUs:      #1 #2 #3\n"));
    CHECK(logged("smp: Brought up 1 node, 4 CPUs\n"));
}

// Two digits of CPUs widen each column by one.
TEST(moreCoresWidenTheColumns) {
    struct Log *log = startLog();
    const unsigned online[] = {1, 9, 10, 11};
    smpLogBroughtUp(log, 12, online, 4);
    CHECK(logged(".... node  #0, CPUs:        #1  #9 #10 #11\n"));
    CHECK(logged("smp: Brought up 1 node, 5 CPUs\n"));
}

// The boot core alone: no configuration lines, and Linux's singular.
TEST(theBootCoreAloneIsOneCpu) {
    struct Log *log = startLog();
    smpLogBroughtUp(log, 2, nullptr, 0);
    CHECK(!logged("Booting SMP configuration"));
    CHECK(logged("smp: Brought up 1 node, 1 CPU\n"));
}

// Linux continues one line to its record's end; ours starts a new one, under the first, past the console's width.
TEST(aLongBringUpWrapsUnderItsFirstLine) {
    struct Log *log = startLog();
    static unsigned online[200];
    for (unsigned index = 0; index < 200; index++) {
        online[index] = index + 1;
    }
    smpLogBroughtUp(log, 201, online, 200);
    CHECK(logged(".... node  #0, CPUs:          #1   #2"));
    // A wrapped line: past its timestamp, the first line's 27 columns, then a two-digit CPU's 2 spaces.
    char wrapped[40] = "] ";
    memset(wrapped + 2, ' ', 29);
    wrapped[31] = '#';
    CHECK(logged(wrapped));
    CHECK(logged(" #200\n"));
    CHECK(logged("smp: Brought up 1 node, 201 CPUs\n"));
}

// Both lists sorted and walked together: each APIC ID on one but not the other is logged, and counted.
TEST(theLoadersCoresAreComparedWithTheMadt) {
    struct Log *log = startLog();
    uint32_t madt[] = {6, 0, 2, 4};
    uint32_t loader[] = {2, 0, 4, 6};
    CHECK_EQUAL(smpCompareCores(log, madt, 4, loader, 4), 0u);
    CHECK(!logged("APIC ID"));
    uint32_t madtMore[] = {6, 0, 8, 2, 4};
    uint32_t loaderOther[] = {2, 0, 5, 4};
    CHECK_EQUAL(smpCompareCores(log, madtMore, 5, loaderOther, 4), 3u);
    CHECK(logged("smp: APIC ID 0x6 is in the MADT, but the loader did not start it\n"));
    CHECK(logged("smp: APIC ID 0x8 is in the MADT, but the loader did not start it\n"));
    CHECK(logged("smp: APIC ID 0x5 was started by the loader, but is not in the MADT\n"));
}
