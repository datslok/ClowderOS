// The kernel's entry, called by the boot loader. For now it starts the serial console, reads the hand-over, logs it
// and halts; phase 1 brings each system up here.
#include <stdint.h>

#include "arch/io.h"
#include "boot/boot.h"
#include "lib/command_line.h"
#define LOG_PREFIX "boot: "
#include "log/log.h"
#include "log/serial.h"

// The boot test's switch: with it on the command line, the kernel ends QEMU through its isa-debug-exit device with
// the pass code (tools/qemu_run.py: EXIT_PORT, KERNEL_PASSED). Only then, as on a real PC the port may be another
// device's.
static constexpr char TEST_EXIT_SETTING[] = "test-exit";
static constexpr uint16_t QEMU_EXIT_PORT = 0x501;
static constexpr uint8_t QEMU_EXIT_PASSED = 0x10;

static constexpr uint64_t BYTES_PER_MIB = 1024 * 1024;

// Static, not on the stack: about 14 KB, and Limine's stack is only promised 64 KB.
static struct BootInfo bootInfo;
static struct SerialPort com1;
static struct LogConsole serialConsole = {.write = serialConsoleWrite, .context = &com1};

// Lines logged before this wait in the log's ring and are sent when the console is added.
static bool startSerialConsole(void) {
    int error = serialStart(&com1, SERIAL_COM1, SERIAL_BAUD_DEFAULT);
    if (error != 0) {
        logWarning("no serial console on COM1 (error %d)", error);
        return false;
    }
    logAddConsole(&kernelLog, &serialConsole);
    logInfo("serial console on COM1 at %u baud", (unsigned)SERIAL_BAUD_DEFAULT);
    return true;
}

static void logHandOver(const struct BootInfo *info) {
    uint64_t usable = 0;
    for (size_t index = 0; index < info->memoryRegionCount; index++) {
        if (info->memoryRegions[index].type == BOOT_MEMORY_USABLE) {
            usable += info->memoryRegions[index].length;
        }
    }
    logInfo("memory map: %zu regions, %llu MiB usable", info->memoryRegionCount,
            (unsigned long long)(usable / BYTES_PER_MIB));
    if (info->hasFramebuffer) {
        logInfo("screen: %llux%llu, %u bits a pixel", (unsigned long long)info->framebuffer.width,
                (unsigned long long)info->framebuffer.height, (unsigned)info->framebuffer.bitsPerPixel);
    } else {
        logWarning("no screen: %s", info->screenRefusal);
    }
    logInfo("command line: %s", info->commandLine);
}

[[noreturn]] static void halt(void) {
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

// The boot test passes when the serial console started, the hand-over passed its checks and kept its screen: QEMU
// always has both, so a lost one there is a check refusing a good one.
[[noreturn]] void kernelMain(void) {
    bool serialStarted = startSerialConsole();
    int error = bootReadHandOver(&bootInfo);
    if (error != 0) {
        logEmergency("hand-over refused: %s (error %d)", bootInfo.refusal, error);
        halt();
    }
    logHandOver(&bootInfo);
    if (serialStarted && bootInfo.hasFramebuffer && commandLineHas(bootInfo.commandLine, TEST_EXIT_SETTING)) {
        portWriteByte(QEMU_EXIT_PORT, QEMU_EXIT_PASSED);
    }
    halt();
}
