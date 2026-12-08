// The date: the kernel's clock (time/kernel_clock.h) plus when it started, read once at boot from the PC's battery
// clock (time/rtc.h). Nothing keeps it up to date: it goes as the clock goes.
#pragma once

#include <stdint.h>

// Nanoseconds since 1970, UTC, Linux's CLOCK_REALTIME; counted from 1970 at boot when no date could be read, as Linux.
uint64_t realTimeNow(void);

// The date is ns since 1970 from now on.
void realTimeSet(uint64_t ns);

// Once the clock runs. The battery clock is taken as UTC, as Linux's kernel does; Windows keeps local time there.
// centuryRegister: the FADT's, 0 for none.
void realTimeStart(uint8_t centuryRegister);
