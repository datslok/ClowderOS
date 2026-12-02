// The test build's stand-in for the kernel's src/arch/io.h: Windows programs cannot touch I/O ports, so the port
// reads and writes go to the fake devices through tests/fake_ports.c. It is found first because the test build puts
// tests/fake before src on its include path (Makefile, TEST_CFLAGS).
#pragma once

#include <stdint.h>

uint8_t portReadByte(uint16_t port);
uint32_t portReadLong(uint16_t port);
void portWriteByte(uint16_t port, uint8_t value);
