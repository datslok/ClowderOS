#include "irq/lines.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "irq/apic.h"
#include "lib/errno.h"
#include "log/log.h"
#include "mm/slab.h"

static struct IoApicSet chips;
static struct IoApicIsa isa;
// The boot core's vectors; each core gets its own map when the others start.
static struct VectorMap bootVectors;

void irqLinesStart(const struct IrqLinesStartup *startup) {
    const struct Madt *madt = startup->madt;
    if (madt == nullptr || madt->ioApicCount == 0) {
        logInfo("IOAPIC: none listed; no device lines until MSI");
        return;
    }
    chips.chips = kmalloc(madt->ioApicCount * sizeof(chips.chips[0]), GFP_KERNEL);
    if (chips.chips == nullptr) {
        logError("IOAPIC: no memory for %zu chips", madt->ioApicCount);
        return;
    }
    chips.capacity = madt->ioApicCount;
    const struct IoApicAccess access = {.ops = &ioApicWindowOps, .map = startup->map, .unmap = startup->unmap};
    for (size_t i = 0; i < madt->ioApicCount; i++) {
        ioApicRegister(&chips, &madt->ioApics[i], &access);
    }
    for (size_t i = 0; i < chips.count; i++) {
        ioApicClear(&chips.chips[i]);
    }
    ioApicIsaBuild(&isa, madt->overrides, madt->overrideCount, startup->sci);
}

int irqLineTakeIsa(unsigned isaIrq, InterruptHandler *handler, struct IrqLine *line) {
    if (isaIrq >= IOAPIC_ISA_LINES) {
        return -EINVAL;
    }
    const struct IoApicLine *isaLine = &isa.lines[isaIrq];
    if (chips.count == 0 || isaLine->gsi == IOAPIC_NO_GSI) {
        return -ENOENT;
    }
    unsigned pin;
    struct IoApic *chip = ioApicFind(&chips, isaLine->gsi, &pin);
    if (chip == nullptr) {
        return -ENOENT;
    }
    int vector = vectorTake(&bootVectors, 1);
    if (vector < 0) {
        return vector;
    }
    *line = (struct IrqLine){
        .chip = chip, .pin = pin, .gsi = isaLine->gsi, .vector = (uint8_t)vector, .level = isaLine->level};
    irqSetHandler(line->vector, handler);
    const struct IoApicRoute route = {
        .vector = line->vector,
        .destination = (uint8_t)apicCoreId(),
        .level = isaLine->level,
        .activeLow = isaLine->activeLow,
    };
    ioApicSetRoute(chip, pin, &route);
    return 0;
}

void irqLineGive(struct IrqLine *line) {
    ioApicMask(line->chip, line->pin, true);
    irqSetHandler(line->vector, nullptr);
    vectorGive(&bootVectors, 1, line->vector);
}

void irqLineMask(const struct IrqLine *line, bool masked) {
    ioApicMask(line->chip, line->pin, masked);
}

void irqLineEnd(const struct IrqLine *line) {
    bool takenAsLevel = apicTakenAsLevel(line->vector);
    apicEoi();
    if (line->level && !takenAsLevel) {
        ioApicEndLevel(line->chip, line->pin, line->vector);
    }
}

// COM1's line on every PC since the first.
static constexpr unsigned COM1_IRQ = 4;
static struct SerialPort *checkedPort;
static struct IrqLine serialLine;
static volatile bool serialTaken;

static void serialInterrupt(struct InterruptFrame *) {
    serialInterruptWhenEmpty(checkedPort, false);
    serialTaken = true;
    irqLineEnd(&serialLine);
}

void irqLinesCheckSerial(struct SerialPort *port) {
    if (!port->working || chips.count == 0) {
        return;
    }
    int error = irqLineTakeIsa(COM1_IRQ, serialInterrupt, &serialLine);
    if (error != 0) {
        logWarning("IOAPIC: COM1's IRQ %u not routed (error %d)", COM1_IRQ, error);
        return;
    }
    checkedPort = port;
    irqLineMask(&serialLine, false);
    serialInterruptWhenEmpty(port, true);
    cpuInterruptsOn();
    for (unsigned i = 0; i < IRQ_WAIT_POLLS && !serialTaken; i++) {
        cpuRelax();
    }
    cpuInterruptsOff();
    serialInterruptWhenEmpty(port, false);
    irqLineGive(&serialLine);
    if (!serialTaken) {
        logError("IOAPIC: COM1's IRQ %u on GSI %u, vector %#x, never came", COM1_IRQ, serialLine.gsi,
                 (unsigned)serialLine.vector);
        return;
    }
    logInfo("IOAPIC: COM1's IRQ %u on GSI %u, vector %#x, taken", COM1_IRQ, serialLine.gsi,
            (unsigned)serialLine.vector);
}
