#include "irq/lines.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "lib/errno.h"
#include "log/log.h"
#include "mm/slab.h"

static struct IoApicSet chips;
static struct IoApicIsa isa;
// Each core's vectors, whether it takes lines yet, and its APIC ID, by core number; coreCount of each.
static struct VectorMap *coreVectors;
static bool *coreEligible;
static uint32_t *coreApicIds;
static size_t coreCount;

// The physical destination a line's entry holds without interrupt remapping: 8 bits, 0xff broadcast.
static constexpr uint32_t IOAPIC_MOST_APIC_ID = 0xfe;

static bool startCores(size_t cores) {
    coreVectors = kzalloc(cores * sizeof(coreVectors[0]), GFP_KERNEL);
    coreEligible = kzalloc(cores * sizeof(coreEligible[0]), GFP_KERNEL);
    coreApicIds = kzalloc(cores * sizeof(coreApicIds[0]), GFP_KERNEL);
    struct IrqCoreHandlers *handlers = kzalloc(cores * sizeof(handlers[0]), GFP_KERNEL);
    if (coreVectors == nullptr || coreEligible == nullptr || coreApicIds == nullptr || handlers == nullptr) {
        kfree(coreVectors);
        kfree(coreEligible);
        kfree(coreApicIds);
        kfree(handlers);
        logError("IOAPIC: no memory for %zu cores' vectors", cores);
        return false;
    }
    irqUseCoreHandlers(handlers, cores, thisCoreNumber);
    coreCount = cores;
    vectorReserve(&coreVectors[0], VECTOR_ISA_FIRST, 16);
    irqLinesCoreOnline(0, apicCoreId());
    return true;
}

void irqLinesCoreOnline(unsigned number, uint32_t apicId) {
    if (number >= coreCount) {
        return;
    }
    coreApicIds[number] = apicId;
    __atomic_store_n(&coreEligible[number], apicId <= IOAPIC_MOST_APIC_ID, __ATOMIC_RELEASE);
}

void irqLinesStart(const struct IrqLinesStartup *startup) {
    if (!startCores(startup->cores)) {
        return;
    }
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
    size_t core = 0;
    int vector = vectorTakeSpread(coreVectors, coreEligible, coreCount, isaLine->level, &core);
    if (vector < 0) {
        return vector;
    }
    *line = (struct IrqLine){.chip = chip,
                             .pin = pin,
                             .gsi = isaLine->gsi,
                             .core = core,
                             .vector = (uint8_t)vector,
                             .level = isaLine->level};
    irqSetCoreHandler(core, line->vector, handler);
    const struct IoApicRoute route = {
        .vector = line->vector,
        .destination = (uint8_t)coreApicIds[core],
        .level = isaLine->level,
        .activeLow = isaLine->activeLow,
    };
    ioApicSetRoute(chip, pin, &route);
    return 0;
}

void irqLineGive(struct IrqLine *line) {
    ioApicMask(line->chip, line->pin, true);
    irqSetCoreHandler(line->core, line->vector, nullptr);
    if (line->level) {
        vectorGive(coreVectors, coreCount, line->vector);
    } else {
        vectorGive(&coreVectors[line->core], 1, line->vector);
    }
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

static struct SerialPort *checkedPort;
static struct IrqLine serialLine;
// Set by the handler, on whichever core the line went to, and that core's number.
static bool serialTaken;
static unsigned serialCore;

static void serialInterrupt(struct InterruptFrame *) {
    serialInterruptWhenEmpty(checkedPort, false);
    serialCore = thisCoreNumber();
    __atomic_store_n(&serialTaken, true, __ATOMIC_RELEASE);
    irqLineEnd(&serialLine);
}

void irqLinesCheckSerial(struct SerialPort *port) {
    if (!port->working || chips.count == 0) {
        return;
    }
    int error = irqLineTakeIsa(SERIAL_COM1_IRQ, serialInterrupt, &serialLine);
    if (error != 0) {
        logWarning("IOAPIC: COM1's IRQ %u not routed (error %d)", SERIAL_COM1_IRQ, error);
        return;
    }
    checkedPort = port;
    __atomic_store_n(&serialTaken, false, __ATOMIC_RELAXED);
    irqLineMask(&serialLine, false);
    serialInterruptWhenEmpty(port, true);
    cpuInterruptsOn();
    bool taken = false;
    for (unsigned i = 0; i < IRQ_WAIT_POLLS && !taken; i++) {
        cpuRelax();
        taken = __atomic_load_n(&serialTaken, __ATOMIC_ACQUIRE);
    }
    cpuInterruptsOff();
    serialInterruptWhenEmpty(port, false);
    irqLineGive(&serialLine);
    if (!taken) {
        logError("IOAPIC: COM1's IRQ %u on GSI %u, vector %#x on CPU#%zu, never came", SERIAL_COM1_IRQ, serialLine.gsi,
                 (unsigned)serialLine.vector, serialLine.core);
        return;
    }
    if (serialCore != serialLine.core) {
        logError("IOAPIC: COM1's IRQ %u routed to CPU#%zu but taken on CPU#%u", SERIAL_COM1_IRQ, serialLine.core,
                 serialCore);
        return;
    }
    logInfo("IOAPIC: COM1's IRQ %u on GSI %u, vector %#x on CPU#%u, taken", SERIAL_COM1_IRQ, serialLine.gsi,
            (unsigned)serialLine.vector, serialCore);
}
