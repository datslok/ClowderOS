# The date and the clock calls

Covers: `src/time/rtc.c`, `src/time/rtc.h`, `src/time/kernel_real_time.c`, `src/time/kernel_real_time.h`, `src/syscall/clock.c`, `src/syscall/clock.h`, `src/sched/cpu_time.c`, `src/sched/cpu_time.h`, `src/syscall/usage.c`, `src/syscall/usage.h`

How the kernel knows the date, and how a program asks for the time by system call; mostly it does not need to (`vdso.md`). The clock underneath: `time.md`; why, with Linux's source: `docs/research/VDSO.md`. Tests: `tests/rtc_test.c`, `tests/clock_calls_test.c`, `tests/cpu_time_test.c`, `tests/programs/clock_check.c` in `boot-elf-test`, whose QEMU is powered on at 2028-02-29T23:30:00 (`--date`).

## The date

- **One number:** nanoseconds from 1970 to when the clock read 0. `realTimeNow` adds `clockNow` to it; nothing keeps it up to date, so idle costs nothing.
- **Read once at boot** (`realTimeStart`), right after the clock starts, from the battery clock in the CMOS, ports 0x70 and 0x71: `rtc: setting system clock to 2028-02-29T23:30:02 UTC (1835479802)`. Taken as UTC, as Linux's kernel does; a PC that runs Windows keeps local time there, so it is off by the time zone. Half a second is added, Linux's `rtc_hctosys`, as the battery clock tells whole seconds.
- **A safe read** (`rtcRead`, Linux's `mc146818_avoid_UIP`): the registers change while they are read, so the seconds come first, then the updating bit, the date, the bit again, the seconds again. The bit set waits 100 µs; a changed second starts over at once. 10,000 tries, a second, then `-EIO`.
- **The formats:** BCD or binary, 24 or 12 hours (Linux's kernel takes 24 for granted). The century comes from the register the FADT names, when it says 20 or more; else years to 69 are the 2000s, as Linux.
- **Without a date** (a broken clock, a day that does not exist, a year past 2261): `rtc: no date from the battery clock (error -5): counting from 1970`. Not read at all when the FADT says there is none.

## The calls

`clock_gettime` (228), `clock_getres` (229), `gettimeofday` (96) and `time` (201), in `syscall/clock.c`. The clock's ID is checked before the address.

| Clock | Answer |
|---|---|
| `CLOCK_REALTIME`, `_COARSE`, `CLOCK_TAI` | The date; atomic time's offset starts at 0, as Linux's |
| `CLOCK_MONOTONIC`, `_RAW`, `_COARSE`, `CLOCK_BOOTTIME` | Since boot; one clock, as nothing slews it or suspends the machine |
| `CLOCK_PROCESS_CPUTIME_ID`, `CLOCK_THREAD_CPUTIME_ID` | How long the caller has run |
| Negative: a process's or a thread's CPU time by ID | Any process's, a thread's only of the caller's process (`pid_for_clock`); user mode's alone, or all of it, which Linux has two clocks for and the libcs use one of |
| The alarm clocks (8, 9), 10, the auxiliary ones (16 to 23) | `-EINVAL`, as Linux without an RTC that can wake the machine, and by default |

- **Coarse clocks are exact,** where Linux's are the last tick's time: there is no tick.
- **The resolution is 1 ns for every clock,** where Linux's coarse ones say a tick. Wine uses the coarse date only at 1 ms or finer.
- **The time zone** `gettimeofday` gives is 0, as Linux's until someone sets it.

**Cost:** a system call and the clock's read; for CPU time, the run queue's lock.

## CPU time

How long a thread has run, and how much of it in user mode and in the kernel, Linux's `utime` and `stime`. A process's is its one thread's until `clone`.

- **All of it** (`threadRuntime`, Linux's `task_sched_runtime`): the thread's queue locked, a running thread counted up to now, on any core.
- **User mode is measured,** where Linux by default samples it at each tick, as there is no tick: the TSC is read at every way into the kernel (`syscallEnterFromUser`) and out (`syscallExitToUser`). A thread changes cores only in the kernel, so a stretch lies on one core and a switch counts nothing.
- **One word a thread** (`struct UserCycles`): the sum of cycles in the kernel, the sum less the TSC at the exit in user mode, so below 0. Another core reads it whole and knows which it is.
- **The kernel's part is the rest** (`cpuTimeSplit`, Linux's `cputime_adjust`): the two always add up to the runtime, and neither goes back when the TSC's rate is refined.
- **The TSC even when the clock is the HPET,** whose read takes a microsecond: its cycles are then turned to nanoseconds by its average rate since the boot (`clockTscSpan`).
- **Interrupts** count as the kernel's time of the thread they came in on, as Linux's without `IRQ_TIME_ACCOUNTING`; an NMI from user mode as the program's.
- **`times`** (100, `syscall/usage.c`): in hundredths of a second, Linux's `USER_HZ`; its answer counts from the boot. The children's are 0 until `fork`.

**Cost:** two `rdtsc`, an addition and a subtraction each trip into the kernel, about 58 cycles on Zen 4, timed in a Windows program: at 100,000 calls a second, 0.14% of a core. Idle costs nothing.

## What a process has used

`getrusage` (98, `syscall/usage.c`): the two times above in microseconds, and what is counted below. `RUSAGE_SELF` and `RUSAGE_THREAD` answer alike until `clone`; `RUSAGE_CHILDREN` all 0 until `fork`; anyone else is `-EINVAL`, before the address is looked at. Tests: `tests/usage_test.c`; `clock_check` and `rseq_check` in `boot-elf-test`.

- **Page faults** (`minorFaults` in `struct Thread`): those handled, the kernel's own on user memory too, as Linux's `mm_account_fault`. A populate counts the pages that were not there yet (`addressSpaceFaultIn`). Major ones, which wait for a disk, and blocks read or written stay 0 until files come from one.
- **Switches,** counted in `schedule` when another thread takes the core: voluntary as the thread slept or ended, else involuntary. A `sched_yield` is involuntary, as Linux's.
- **Memory** (`heldPages` in `struct AddressSpace`, Linux's RSS): each page mapped, the vDSO's too, the shared zero page not. One exact counter on the cache line of the space's lock, which every fault writes; Linux's is one a core, its quick sum a guess.
- **The peak** is noted only when pages go, as the count passes it only by growing: the answer is the larger of that and the count now (Linux's `hiwater_rss`).

**Cost:** one atomic addition a page mapped, one subtraction a batch of up to 512 unmapped, an addition a fault and a switch. Idle costs nothing.
