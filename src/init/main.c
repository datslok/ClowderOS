// The kernel's entry, called by the boot loader. For now it starts the serial port, checks the hand-over and halts;
// phase 1 brings each system up here.
#include <stdint.h>

#include "arch/io.h"
#include "boot/boot.h"
#include "lib/command_line.h"
#include "log/serial.h"

// The boot test's switch: with it on the command line, the kernel ends QEMU through its isa-debug-exit device with
// the pass code (tools/qemu_run.py: EXIT_PORT, KERNEL_PASSED). Only then, as on a real PC the port may be another
// device's.
static constexpr char TEST_EXIT_SETTING[] = "test-exit";
static constexpr uint16_t QEMU_EXIT_PORT = 0x501;
static constexpr uint8_t QEMU_EXIT_PASSED = 0x10;

// The serial port's first words; the boot test looks for them in QEMU's serial log (Makefile, boot-test).
static constexpr char SERIAL_HELLO[] = "Whisker: serial port up\n";

// Static, not on the stack: about 14 KB, and Limine's stack is only promised 64 KB.
static struct BootInfo bootInfo;
static struct SerialPort com1;

// The boot test passes when the serial port started, the hand-over passed its checks and kept its screen: QEMU always
// has both, so a lost one there is a check refusing a good one.
[[noreturn]] void kernelMain(void) {
    bool serialStarted = serialStart(&com1, SERIAL_COM1, SERIAL_BAUD_DEFAULT) == 0;
    serialWrite(&com1, SERIAL_HELLO, sizeof(SERIAL_HELLO) - 1);
    if (serialStarted && bootReadHandOver(&bootInfo) == 0 && bootInfo.hasFramebuffer &&
        commandLineHas(bootInfo.commandLine, TEST_EXIT_SETTING)) {
        portWriteByte(QEMU_EXIT_PORT, QEMU_EXIT_PASSED);
    }
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
