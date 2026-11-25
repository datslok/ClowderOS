// The kernel's entry, called by the boot loader. For now it only halts: phase 1 reads Limine's hand-over here.
[[noreturn]] void kernelMain(void) {
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
