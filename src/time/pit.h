// The 8254 PIT's channel 0 as the shared timer (time/broadcast.h) where there is no HPET with a legacy route, as
// Linux's i8253 clockevent (docs/research/TIMER_BROADCAST.md): one-shot on ISA IRQ 0, at most 27 ms a wait, so an
// idle machine wakes every 27 ms, a limit of the hardware. Ports written directly; the test build's fake ports record
// them. Called only under the broadcast's lock: the PIT's writes come in pairs.
#pragma once

#include <stdint.h>

static constexpr uint16_t PIT_CH0 = 0x40;
static constexpr uint16_t PIT_MODE = 0x43;
static constexpr uint64_t PIT_TICK_RATE = 1'193'182;
// Linux's: channel 0, low byte then high, binary; mode 4 (a strobe at the count's end) for one-shot, mode 0 to stop.
static constexpr uint8_t PIT_MODE_ONE_SHOT = 0x38;
static constexpr uint8_t PIT_MODE_STOP = 0x30;
// Linux's limits: 0xf ticks (12.6 µs) to 0x7fff (27.46 ms).
static constexpr uint16_t PIT_MIN_DELTA = 0xf;
static constexpr uint16_t PIT_MAX_DELTA = 0x7fff;

struct PitEvent {
    // In one-shot mode: a count written now starts a wait.
    bool oneShot;
};

// The count for a wait of ns, rounded up, clamped to the limits.
uint16_t pitCountFor(uint64_t ns);

// A wait of ns armed, the mode set first after a stop, as Linux's pit_set_oneshot then pit_next_event.
void pitEventArm(struct PitEvent *pit, uint64_t ns);

// Linux's clockevent_i8253_disable: the mode written, a count of 0 loaded, the mode again. The datasheet stops the
// counter at the mode's write; QEMU only at its next interrupt, KVM's at a count's, and Hyper-V's keeps firing in
// mode 0 while it counts.
void pitEventStop(struct PitEvent *pit);
