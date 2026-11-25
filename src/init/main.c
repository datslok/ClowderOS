// The kernel's entry, called by the boot loader. For now it only checks the hand-over and halts; phase 1 brings
// each system up here.
#include <stdint.h>

#include "arch/io.h"
#include "boot/boot.h"
#include "lib/command_line.h"

// The boot test's switch: with it on the command line, the kernel ends QEMU through its isa-debug-exit device with
// the pass code (tools/qemu_run.py: EXIT_PORT, KERNEL_PASSED). Only then, as on a real PC the port may be another
// device's.
static constexpr char TEST_EXIT_SETTING[] = "test-exit";
static constexpr uint16_t QEMU_EXIT_PORT = 0x501;
static constexpr uint8_t QEMU_EXIT_PASSED = 0x10;

// Static, not on the stack: about 14 KB, and Limine's stack is only promised 64 KB.
static struct BootInfo bootInfo;

// The boot test passes when the hand-over passed its checks and kept its screen: QEMU always has one, hidden or not, so
// a lost screen there is a check refusing a good one.
[[noreturn]] void kernelMain(void) {
    if (bootReadHandOver(&bootInfo) == 0 && bootInfo.hasFramebuffer &&
        commandLineHas(bootInfo.commandLine, TEST_EXIT_SETTING)) {
        portWriteByte(QEMU_EXIT_PORT, QEMU_EXIT_PASSED);
    }
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
