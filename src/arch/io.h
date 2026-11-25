// x86's I/O ports: the separate address space of old devices (the serial port, QEMU's exit device).
#pragma once

#include <stdint.h>

static inline void portWriteByte(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}
