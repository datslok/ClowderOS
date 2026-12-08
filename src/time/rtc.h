// The PC's battery clock, the MC146818 RTC in the CMOS, read once at boot for the date (docs/research/VDSO.md), as
// Linux's mc146818_get_time. It ticks by itself and its registers may change while they are read, so a read counts
// only when no update was near it. Pure: the registers and the wait are the caller's.
#pragma once

#include <stdint.h>

enum RtcRegister : uint8_t {
    RTC_SECONDS = 0,
    RTC_MINUTES = 2,
    RTC_HOURS = 4,
    RTC_DAY_OF_MONTH = 7,
    RTC_MONTH = 8,
    RTC_YEAR = 9,
    RTC_STATUS_A = 10,
    RTC_STATUS_B = 11,
};
// Status A: an update is under way, or begins within 244 us.
static constexpr uint8_t RTC_UPDATING = 0x80;
// Status B: values are plain binary, not BCD; hours run 0-23, not 1-12 with the top bit for the afternoon.
static constexpr uint8_t RTC_BINARY = 0x04;
static constexpr uint8_t RTC_24_HOURS = 0x02;
static constexpr uint8_t RTC_AFTERNOON = 0x80;

// Linux's: a try each 100 us, for a second.
static constexpr unsigned RTC_WAIT_US = 100;
static constexpr unsigned RTC_TRIES = 10'000;

struct Rtc {
    uint8_t (*read)(void *context, uint8_t index);
    void (*wait_us)(void *context, unsigned us);
    void *context;
    // The register holding the century (the FADT's), 0 for none.
    uint8_t centuryRegister;
};

struct Date {
    unsigned year;
    unsigned month;
    unsigned day;
    unsigned hour;
    unsigned minute;
    unsigned second;
};

// The RTC's date. -EIO when an update was near every try for a second: broken, or not there. -EINVAL for a date that
// does not exist, or past 2261, where Linux's signed nanoseconds end.
int rtcRead(const struct Rtc *rtc, struct Date *date);

// Seconds from 1970 to a valid date, taken as UTC.
uint64_t dateToSeconds(const struct Date *date);
