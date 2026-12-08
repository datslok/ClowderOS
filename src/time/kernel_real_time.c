#include "time/kernel_real_time.h"

#include "arch/cpu.h"
#include "arch/io.h"
#include "lib/time_units.h"
#define LOG_PREFIX "rtc: "
#include "log/log.h"
#include "time/kernel_clock.h"
#include "time/rtc.h"

static constexpr uint16_t CMOS_INDEX = 0x70;
static constexpr uint16_t CMOS_DATA = 0x71;
// The index port's top bit turns NMIs off: always written as 0.
static constexpr uint8_t CMOS_INDEX_MASK = 0x7f;

// The date when the clock read 0. One word, so a reader never sees half of a change.
static uint64_t realTimeAtZero;

uint64_t realTimeNow(void) {
    return __atomic_load_n(&realTimeAtZero, __ATOMIC_RELAXED) + clockNow();
}

void realTimeSet(uint64_t ns) {
    __atomic_store_n(&realTimeAtZero, ns - clockNow(), __ATOMIC_RELAXED);
}

static uint8_t readCmos(void *, uint8_t index) {
    portWriteByte(CMOS_INDEX, index & CMOS_INDEX_MASK);
    return portReadByte(CMOS_DATA);
}

static void wait_us(void *, unsigned us) {
    uint64_t end = clockNow() + us * NS_PER_US;
    while (clockNow() < end) {
        cpuRelax();
    }
}

// Half a second is added, as Linux's rtc_hctosys: the battery clock tells whole seconds, so on average it is that
// much behind.
void realTimeStart(uint8_t centuryRegister) {
    const struct Rtc rtc = {.read = readCmos, .wait_us = wait_us, .centuryRegister = centuryRegister};
    struct Date date;
    int error = rtcRead(&rtc, &date);
    if (error != 0) {
        logError("no date from the battery clock (error %d): counting from 1970", error);
        return;
    }
    uint64_t seconds = dateToSeconds(&date);
    realTimeSet(seconds * NS_PER_SECOND + NS_PER_SECOND / 2);
    logInfo("setting system clock to %04u-%02u-%02uT%02u:%02u:%02u UTC (%llu)", date.year, date.month, date.day,
            date.hour, date.minute, date.second, (unsigned long long)seconds);
}
