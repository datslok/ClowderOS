#include "time/rtc.h"

#include "lib/errno.h"

static constexpr unsigned FIRST_YEAR = 1970;
static constexpr unsigned LAST_YEAR = 2261;

// The registers as read, the century's and status B with them.
struct RawDate {
    uint8_t second;
    uint8_t minute;
    uint8_t hour;
    uint8_t day;
    uint8_t month;
    uint8_t year;
    uint8_t century;
    uint8_t statusB;
};

static uint8_t readRegister(const struct Rtc *rtc, uint8_t index) {
    return rtc->read(rtc->context, index);
}

static bool updating(const struct Rtc *rtc) {
    return (readRegister(rtc, RTC_STATUS_A) & RTC_UPDATING) != 0;
}

// One try of Linux's mc146818_avoid_UIP. The seconds are read before the updating bit and again after everything: an
// SMI or a hypervisor may stop us for longer than an update lasts, and the bit alone would not show it.
static bool readOnce(const struct Rtc *rtc, struct RawDate *raw, bool *wait) {
    *wait = false;
    raw->second = readRegister(rtc, RTC_SECONDS);
    if (updating(rtc)) {
        *wait = true;
        return false;
    }
    raw->minute = readRegister(rtc, RTC_MINUTES);
    raw->hour = readRegister(rtc, RTC_HOURS);
    raw->day = readRegister(rtc, RTC_DAY_OF_MONTH);
    raw->month = readRegister(rtc, RTC_MONTH);
    raw->year = readRegister(rtc, RTC_YEAR);
    raw->century = rtc->centuryRegister != 0 ? readRegister(rtc, rtc->centuryRegister) : 0;
    raw->statusB = readRegister(rtc, RTC_STATUS_B);
    if (updating(rtc)) {
        *wait = true;
        return false;
    }
    return readRegister(rtc, RTC_SECONDS) == raw->second;
}

static unsigned fromRegister(uint8_t value, uint8_t statusB) {
    return (statusB & RTC_BINARY) != 0 ? value : (value >> 4) * 10u + (value & 0xf);
}

// Linux's kernel takes 24 hours for granted; a 12-hour clock would put it half a day off.
static unsigned hourFrom(uint8_t value, uint8_t statusB) {
    if ((statusB & RTC_24_HOURS) != 0) {
        return fromRegister(value, statusB);
    }
    unsigned hour = fromRegister(value & (uint8_t)~RTC_AFTERNOON, statusB);
    if (hour < 1 || hour > 12) {
        return 24;
    }
    return hour % 12 + ((value & RTC_AFTERNOON) != 0 ? 12 : 0);
}

// Linux's: a century past 19 counts; else years to 69 are the 2000s.
static unsigned yearFrom(unsigned year, unsigned century) {
    if (century > 19) {
        return century * 100 + year;
    }
    return year + (year < 70 ? 2000 : 1900);
}

static bool leapYear(unsigned year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static unsigned daysInMonth(unsigned year, unsigned month) {
    static const uint8_t DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return DAYS[month - 1] + (month == 2 && leapYear(year) ? 1u : 0u);
}

// Linux's rtc_valid_tm.
static bool dateValid(const struct Date *date) {
    return date->year >= FIRST_YEAR && date->year <= LAST_YEAR && date->month >= 1 && date->month <= 12 &&
           date->day >= 1 && date->day <= daysInMonth(date->year, date->month) && date->hour < 24 &&
           date->minute < 60 && date->second < 60;
}

int rtcRead(const struct Rtc *rtc, struct Date *date) {
    struct RawDate raw;
    bool wait;
    unsigned tries = 1;
    while (!readOnce(rtc, &raw, &wait)) {
        if (tries++ == RTC_TRIES) {
            return -EIO;
        }
        if (wait) {
            rtc->wait_us(rtc->context, RTC_WAIT_US);
        }
    }
    *date = (struct Date){
        .year = yearFrom(fromRegister(raw.year, raw.statusB), fromRegister(raw.century, raw.statusB)),
        .month = fromRegister(raw.month, raw.statusB),
        .day = fromRegister(raw.day, raw.statusB),
        .hour = hourFrom(raw.hour, raw.statusB),
        .minute = fromRegister(raw.minute, raw.statusB),
        .second = fromRegister(raw.second, raw.statusB),
    };
    return dateValid(date) ? 0 : -EINVAL;
}

// The leap days before a year, from year 1.
static uint64_t leapDaysBefore(unsigned year) {
    unsigned last = year - 1;
    return last / 4 - last / 100 + last / 400;
}

uint64_t dateToSeconds(const struct Date *date) {
    uint64_t days = (date->year - FIRST_YEAR) * 365ull + leapDaysBefore(date->year) - leapDaysBefore(FIRST_YEAR);
    for (unsigned month = 1; month < date->month; month++) {
        days += daysInMonth(date->year, month);
    }
    days += date->day - 1;
    return ((days * 24 + date->hour) * 60 + date->minute) * 60 + date->second;
}
