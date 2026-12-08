// The battery clock (time/rtc.h) on a fake one: its formats, an update near a read, the date's arithmetic. Expected
// seconds are Python's datetime.
#include "lib/errno.h"
#include "test.h"
#include "time/rtc.h"

static constexpr uint8_t CENTURY = 0x32;

// Registers, and an event before the given read, counted from 1: the next second arrives, or the updating bit goes up
// for some reads of it.
struct FakeRtc {
    uint8_t registers[128];
    unsigned reads;
    unsigned tickAt;
    unsigned updatingFrom;
    unsigned updatingReads;
    unsigned waits;
    unsigned waited_us;
};

static struct FakeRtc fake;

static uint8_t readFake(void *, uint8_t index) {
    fake.reads++;
    if (fake.reads == fake.tickAt) {
        fake.registers[RTC_SECONDS] = 0;
        fake.registers[RTC_MINUTES] = 0;
        fake.registers[RTC_HOURS]++;
    }
    if (index == RTC_STATUS_A && fake.reads >= fake.updatingFrom && fake.updatingReads > 0) {
        fake.updatingReads--;
        return fake.registers[index] | RTC_UPDATING;
    }
    return fake.registers[index];
}

static void waitFake(void *, unsigned us) {
    fake.waits++;
    fake.waited_us += us;
}

static int readDate(struct Date *date, uint8_t centuryRegister) {
    const struct Rtc rtc = {.read = readFake, .wait_us = waitFake, .centuryRegister = centuryRegister};
    return rtcRead(&rtc, date);
}

// 2026-12-08 21:59:59 as most PCs keep it: BCD, 24 hours.
static void setUp(void) {
    fake = (struct FakeRtc){};
    fake.registers[RTC_SECONDS] = 0x59;
    fake.registers[RTC_MINUTES] = 0x59;
    fake.registers[RTC_HOURS] = 0x21;
    fake.registers[RTC_DAY_OF_MONTH] = 0x08;
    fake.registers[RTC_MONTH] = 0x12;
    fake.registers[RTC_YEAR] = 0x26;
    fake.registers[RTC_STATUS_A] = 0x26;
    fake.registers[RTC_STATUS_B] = RTC_24_HOURS;
    fake.registers[CENTURY] = 0x20;
}

static void checkDate(const struct Date *date, unsigned year, unsigned hour) {
    CHECK_EQUAL(date->year, year);
    CHECK_EQUAL(date->month, 12u);
    CHECK_EQUAL(date->day, 8u);
    CHECK_EQUAL(date->hour, hour);
    CHECK_EQUAL(date->minute, 59u);
    CHECK_EQUAL(date->second, 59u);
}

TEST(rtcReadsBcdAndBinary) {
    struct Date date;
    setUp();
    CHECK_EQUAL(readDate(&date, 0), 0);
    checkDate(&date, 2026, 21);
    CHECK_EQUAL(fake.waits, 0u);
    fake.registers[RTC_STATUS_B] |= RTC_BINARY;
    fake.registers[RTC_SECONDS] = 59;
    fake.registers[RTC_MINUTES] = 59;
    fake.registers[RTC_HOURS] = 21;
    fake.registers[RTC_MONTH] = 12;
    fake.registers[RTC_YEAR] = 26;
    fake.registers[CENTURY] = 20;
    CHECK_EQUAL(readDate(&date, CENTURY), 0);
    checkDate(&date, 2026, 21);
}

static unsigned hourOf(uint8_t value) {
    struct Date date = {.hour = 99};
    fake.registers[RTC_HOURS] = value;
    return readDate(&date, 0) == 0 ? date.hour : 99;
}

// 12 comes before 1, morning and afternoon; 0 and 13 do not exist.
TEST(rtcReadsTwelveHourClocks) {
    setUp();
    fake.registers[RTC_STATUS_B] = 0;
    CHECK_EQUAL(hourOf(0x12), 0u);
    CHECK_EQUAL(hourOf(0x01), 1u);
    CHECK_EQUAL(hourOf(0x11), 11u);
    CHECK_EQUAL(hourOf(0x92), 12u);
    CHECK_EQUAL(hourOf(0x81), 13u);
    CHECK_EQUAL(hourOf(0x91), 23u);
    CHECK_EQUAL(hourOf(0x00), 99u);
    CHECK_EQUAL(hourOf(0x13), 99u);
    CHECK_EQUAL(hourOf(0x80), 99u);
}

static unsigned yearOf(uint8_t year, uint8_t century, uint8_t centuryRegister) {
    struct Date date = {};
    fake.registers[RTC_YEAR] = year;
    fake.registers[CENTURY] = century;
    return readDate(&date, centuryRegister) == 0 ? date.year : 0;
}

// mc146818_get_time's rule: 70 to 99 are the 1900s unless a century past 19 says otherwise.
TEST(rtcFindsTheCenturyAsLinux) {
    setUp();
    CHECK_EQUAL(yearOf(0x69, 0x21, 0), 2069u);
    CHECK_EQUAL(yearOf(0x70, 0x21, 0), 1970u);
    CHECK_EQUAL(yearOf(0x99, 0x19, CENTURY), 1999u);
    CHECK_EQUAL(yearOf(0x26, 0x19, CENTURY), 2026u);
    CHECK_EQUAL(yearOf(0x26, 0x00, CENTURY), 2026u);
    CHECK_EQUAL(yearOf(0x70, 0x20, CENTURY), 2070u);
    CHECK_EQUAL(yearOf(0x26, 0x21, CENTURY), 2126u);
    CHECK_EQUAL(yearOf(0x61, 0x22, CENTURY), 2261u);
    CHECK_EQUAL(yearOf(0x62, 0x22, CENTURY), 0u);
}

// Reads 1 and 2 are the seconds and status A; 9 is status A again, 10 the seconds again. 21:59:59 turning 22:00:00
// after the minutes were read would be 22:59:59 or 21:00:00.
TEST(rtcReadsAgainWhenTheSecondTurns) {
    for (unsigned read = 1; read <= 10; read++) {
        struct Date date;
        setUp();
        fake.tickAt = read;
        CHECK_EQUAL(readDate(&date, 0), 0);
        CHECK_EQUAL(dateToSeconds(&date) % 86'400, 22 * 3600u);
        CHECK_EQUAL(fake.waits, 0u);
        CHECK_EQUAL(fake.reads, read == 1 ? 10u : 20u);
    }
}

// The updating bit before the date is read, then after: each waits 100 us and starts over.
TEST(rtcWaitsForAnUpdate) {
    struct Date date;
    setUp();
    fake.updatingFrom = 1;
    fake.updatingReads = 3;
    CHECK_EQUAL(readDate(&date, 0), 0);
    CHECK_EQUAL(fake.waited_us, 300u);
    CHECK_EQUAL(fake.reads, 16u);
    setUp();
    fake.updatingFrom = 9;
    fake.updatingReads = 1;
    CHECK_EQUAL(readDate(&date, 0), 0);
    CHECK_EQUAL(fake.waited_us, 100u);
    CHECK_EQUAL(fake.reads, 19u);
}

// No RTC: the bus reads all ones.
TEST(rtcGivesUpAfterASecond) {
    struct Date date;
    setUp();
    fake.updatingReads = UINT32_MAX;
    CHECK_EQUAL(readDate(&date, 0), -EIO);
    CHECK_EQUAL(fake.waited_us, 999'900u);
}

static int errorWith(uint8_t index, uint8_t value) {
    struct Date date;
    setUp();
    fake.registers[index] = value;
    return readDate(&date, 0);
}

TEST(rtcRefusesDatesThatDoNotExist) {
    CHECK_EQUAL(errorWith(RTC_SECONDS, 0x60), -EINVAL);
    CHECK_EQUAL(errorWith(RTC_MINUTES, 0x60), -EINVAL);
    CHECK_EQUAL(errorWith(RTC_HOURS, 0x24), -EINVAL);
    CHECK_EQUAL(errorWith(RTC_DAY_OF_MONTH, 0), -EINVAL);
    CHECK_EQUAL(errorWith(RTC_DAY_OF_MONTH, 0x31), 0);
    CHECK_EQUAL(errorWith(RTC_DAY_OF_MONTH, 0x32), -EINVAL);
    CHECK_EQUAL(errorWith(RTC_MONTH, 0), -EINVAL);
    CHECK_EQUAL(errorWith(RTC_MONTH, 0x13), -EINVAL);
    struct Date date;
    setUp();
    fake.registers[RTC_MONTH] = 0x02;
    fake.registers[RTC_DAY_OF_MONTH] = 0x29;
    CHECK_EQUAL(readDate(&date, 0), -EINVAL);
    fake.registers[RTC_YEAR] = 0x28;
    CHECK_EQUAL(readDate(&date, 0), 0);
    fake.registers[RTC_YEAR] = 0x00;
    CHECK_EQUAL(readDate(&date, 0), 0);
    fake.registers[CENTURY] = 0x21;
    CHECK_EQUAL(readDate(&date, CENTURY), -EINVAL);
}

static uint64_t seconds(unsigned year, unsigned month, unsigned day) {
    return dateToSeconds(&(struct Date){.year = year, .month = month, .day = day});
}

TEST(datesBecomeSecondsSince1970) {
    CHECK_EQUAL(seconds(1970, 1, 1), 0u);
    CHECK_EQUAL(seconds(1972, 2, 29), 68'169'600u);
    CHECK_EQUAL(seconds(1972, 3, 1), 68'256'000u);
    CHECK_EQUAL(seconds(2000, 3, 1), 951'868'800u);
    CHECK_EQUAL(seconds(2100, 3, 1), 4'107'542'400u);
    CHECK_EQUAL(seconds(2261, 12, 31), 9'214'560'000u);
    const struct Date date = {.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 30, .second = 7};
    CHECK_EQUAL(dateToSeconds(&date), 1'835'479'807u);
}
