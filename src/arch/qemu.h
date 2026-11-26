// QEMU's isa-debug-exit device: a value written to its port ends QEMU, and the test runner reads it
// (tools/qemu_run.py: EXIT_PORT and the KERNEL_ codes, the same numbers). Only under the boot tests' switch: on a real
// PC the port may be another device's.
#pragma once

#include <stdint.h>

#include "arch/io.h"

static constexpr uint16_t QEMU_EXIT_PORT = 0x501;
static constexpr uint8_t QEMU_EXIT_PASSED = 0x10;
static constexpr uint8_t QEMU_EXIT_PANICKED = 0x30;

static inline void qemuExit(uint8_t code) {
    portWriteByte(QEMU_EXIT_PORT, code);
}
