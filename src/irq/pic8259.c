#include "irq/pic8259.h"

#include "arch/io.h"
#include "irq/vectors.h"
#include "log/log.h"

static constexpr uint16_t MASTER_COMMAND = 0x20;
static constexpr uint16_t MASTER_DATA = 0x21;
static constexpr uint16_t SLAVE_COMMAND = 0xa0;
static constexpr uint16_t SLAVE_DATA = 0xa1;
// ICW1: edge triggered, cascaded, an ICW4 to follow; ICW4: 8086 mode, normal EOI.
static constexpr uint8_t ICW1_INIT = 0x11;
static constexpr uint8_t ICW4_8086 = 0x01;
// The slave hangs on the master's line 2.
static constexpr uint8_t CASCADE_LINE = 2;
static constexpr uint8_t ALL_MASKED = 0xff;

// Linux's io_delay: a write to the POST port takes about a microsecond, and there is no clock yet to wait by.
static constexpr uint16_t DELAY_PORT = 0x80;

static void delay(unsigned microseconds) {
    for (unsigned i = 0; i < microseconds; i++) {
        portWriteByte(DELAY_PORT, 0);
    }
}

// Linux's outb_pic: "some accesses to PIC on motherboard or in chipset must be at least one microsecond".
static void writeSlowly(uint16_t port, uint8_t value) {
    portWriteByte(port, value);
    delay(2);
}

static bool probe(void) {
    uint8_t probeMask = (uint8_t)~(1u << CASCADE_LINE);
    portWriteByte(SLAVE_DATA, ALL_MASKED);
    portWriteByte(MASTER_DATA, probeMask);
    return portReadByte(MASTER_DATA) == probeMask;
}

bool pic8259Silence(bool pcatCompat) {
    if (!pcatCompat && !probe()) {
        logInfo("Using NULL legacy PIC");
        return false;
    }
    portWriteByte(MASTER_DATA, ALL_MASKED);
    writeSlowly(MASTER_COMMAND, ICW1_INIT);
    writeSlowly(MASTER_DATA, VECTOR_ISA_FIRST);
    writeSlowly(MASTER_DATA, 1u << CASCADE_LINE);
    writeSlowly(MASTER_DATA, ICW4_8086);
    writeSlowly(SLAVE_COMMAND, ICW1_INIT);
    writeSlowly(SLAVE_DATA, VECTOR_ISA_FIRST + 8);
    writeSlowly(SLAVE_DATA, CASCADE_LINE);
    writeSlowly(SLAVE_DATA, ICW4_8086);
    // "wait for 8259A to initialize", Linux's udelay(100); the masks then, as an ICW1 cleared them.
    delay(100);
    portWriteByte(MASTER_DATA, ALL_MASKED);
    portWriteByte(SLAVE_DATA, ALL_MASKED);
    return true;
}
