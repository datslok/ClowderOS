# Two kinds of output, two rules: the freestanding kernel (an ELF file) and the Windows test program.
# Why each flag is here: docs/architecture/build.md.

CC := clang
LD := ld.lld
BUILD := build

# Every file matching $(2) under folder $(1), at any depth.
findFiles = $(foreach entry,$(wildcard $(1)/*),$(call findFiles,$(entry),$(2)) $(filter $(subst *,%,$(2)),$(entry)))

# A recipe copying the first prerequisite to the target, its folder made first.
# For a comma inside a function's argument.
COMMA := ,
copyFile = @mkdir -p $(dir $@) && cp $< $@

WARNINGS := -Wall -Wextra -Werror

# Where the kernel is linked, the bottom of the top 2 GiB; Limine slides it higher (kaslr in src/boot/limine.conf).
# Its one home, given to the linker script and to the code that checks where Limine put it (both builds, so the tests
# check it too).
KERNEL_VIRTUAL_BASE := 0xffffffff80000000

# The kernel's version, its one home; the boot banner shows it (src/init/version.c).
VERSION := 0.1.0

# Frame pointers kept, leaf functions' too, so a panic can walk its call stack (src/arch/frames.h); about 3% more code,
# by Linux's measure (docs/research/LOGGING.md). Position-independent, so the loader can slide it (KASLR): 0.35% more
# code, every symbol reached directly, never through a GOT (docs/research/KASLR.md).
# Every call and jump by pointer, and every return, goes to a thunk of ours by a 6-byte branch, rewritten at boot for
# the CPU (docs/architecture/retpolines.md): 2.1% and 1.8% more code.
KERNEL_CFLAGS := -target x86_64-unknown-none-elf -std=c23 $(WARNINGS) -O2 -g \
    -ffreestanding -nostdlibinc -fno-stack-protector -fno-stack-check -fPIE -fdirect-access-external-data -fno-builtin \
    -ffunction-sections -fdata-sections -fno-omit-frame-pointer -mno-omit-leaf-frame-pointer \
    -mretpoline-external-thunk -mindirect-branch-cs-prefix -mfunction-return=thunk-extern \
    -mno-red-zone -mno-80387 -mno-mmx -mno-sse -mno-sse2 \
    -Isrc -isystem external/limine-protocol/include -DKERNEL_VIRTUAL_BASE=$(KERNEL_VIRTUAL_BASE) -MMD -MP
KERNEL_LDFLAGS := -m elf_x86_64 -nostdlib -pie --no-dynamic-linker -z text -z pack-relative-relocs \
    -z max-page-size=0x1000 --gc-sections \
    --defsym=KERNEL_VIRTUAL_BASE=$(KERNEL_VIRTUAL_BASE) -T src/arch/kernel.ld

# tests/fake first: its arch/io.h stands in for the kernel's, as Windows programs cannot touch I/O ports.
TEST_CFLAGS := -std=c23 $(WARNINGS) -O2 -g -Itests/fake -Isrc -isystem external/limine-protocol/include \
    -DKERNEL_VIRTUAL_BASE=$(KERNEL_VIRTUAL_BASE) -MMD -MP
TEST_LDFLAGS := -fuse-ld=lld

# The console's fonts, drawn as text, turned into C by a script (docs/architecture/console.md); built into the kernel
# and the tests alike.
FONTS := $(call findFiles,src,*.font)
FONT_SOURCES := $(FONTS:src/%.font=$(BUILD)/generated/%.c)
# The panic screen's cat, drawn as text the same way (docs/architecture/console.md).
PICTURES := $(call findFiles,src,*.picture)
PICTURE_SOURCES := $(PICTURES:src/%.picture=$(BUILD)/generated/%.c)
GENERATED_SOURCES := $(FONT_SOURCES) $(PICTURE_SOURCES)

# src/vdso/ runs in programs, so it is built apart.
VDSO_SOURCES := $(call findFiles,src/vdso,*.c)
VDSO_ASSEMBLY := $(call findFiles,src/vdso,*.S)
KERNEL_SOURCES := $(filter-out $(VDSO_SOURCES),$(call findFiles,src,*.c)) $(GENERATED_SOURCES)
# Assembly, preprocessed by Clang (.S), for what C cannot say: the interrupt entry stubs.
KERNEL_ASSEMBLY := $(filter-out $(VDSO_ASSEMBLY),$(call findFiles,src,*.S))
KERNEL_OBJECTS := $(KERNEL_SOURCES:%.c=$(BUILD)/kernel/%.o) $(KERNEL_ASSEMBLY:%.S=$(BUILD)/kernel/%.o)
# The tests build the kernel's lib/, arch/, boot/, settings/, log/, mm/, speculation/, irq/, acpi/, time/, smp/, mce/ and sched/ too:
# their C needs no hardware, or reaches it through the fake ports (tests/fake), so it is tested on Windows. arch/'s
# assembly too: the tests read the stubs' bytes and run the switch between stacks; and the vDSO's ChaCha20. Not
# boot/limine.c: it holds the
# requests a real Limine answers; nor arch/per_core.c: it reads the linker script's per-core section and writes GS,
# which Windows keeps its thread data in (tests/fake); nor arch/idle.c: it reads the idle section's bounds. Not the
# kernel glue of mce/, smp/, sched/, syscall/ and proc/: it drives the real cores. Nor tests/programs/: Linux programs.
TEST_SOURCES := $(filter-out tests/programs/%,$(call findFiles,tests,*.c)) $(call findFiles,src/lib,*.c)    $(filter-out src/arch/per_core.c src/arch/idle.c,$(call findFiles,src/arch,*.c)) \
    $(call findFiles,src/settings,*.c) $(call findFiles,src/log,*.c) $(call findFiles,src/mm,*.c) $(call findFiles,src/speculation,*.c) \
    $(call findFiles,src/irq,*.c) $(call findFiles,src/acpi,*.c) $(call findFiles,src/time,*.c) \
    $(filter-out src/mce/kernel_mce.c,$(call findFiles,src/mce,*.c)) $(filter-out src/smp/wake.c src/smp/kernel_trampoline.c src/smp/kernel_stop.c src/smp/kernel_backtrace.c src/smp/kernel_call.c,$(call findFiles,src/smp,*.c)) $(GENERATED_SOURCES) \
    $(filter-out src/boot/limine.c,$(call findFiles,src/boot,*.c)) \
    $(filter-out src/sched/kernel_%,$(call findFiles,src/sched,*.c)) \
    $(filter-out src/syscall/kernel_%,$(call findFiles,src/syscall,*.c)) $(filter-out src/proc/kernel_%,$(call findFiles,src/proc,*.c))
TEST_ASSEMBLY := $(call findFiles,src/arch,*.S) src/vdso/chacha20.S
TEST_OBJECTS := $(TEST_SOURCES:%.c=$(BUILD)/tests/%.o) $(TEST_ASSEMBLY:%.S=$(BUILD)/tests/%.o)

KERNEL := $(BUILD)/whisker.elf
THUNK_PLACES := $(BUILD)/generated/arch/thunk_places.S
THUNK_PLACES_OBJECT := $(THUNK_PLACES:%.S=$(BUILD)/kernel/%.o)
# The boot folder: what a UEFI disk holds, Limine at the path firmware looks for (docs/architecture/external.md).
BOOT_FOLDER := $(BUILD)/boot
BOOT_FILES := $(BOOT_FOLDER)/EFI/BOOT/BOOTX64.EFI $(BOOT_FOLDER)/limine.conf $(BOOT_FOLDER)/whisker.elf
# The boot tests, each booting the kernel in a hidden QEMU for seconds (docs/architecture/boot-tests.md). Each has its own
# folder, build/<name>/: the boot folder with switches added to the kernel's command line, and passes when the kernel
# ends as wanted and these lines are in its serial log, so the log and the panic are checked on QEMU's own hardware.
BOOT_TESTS := boot-test boot-panic-test boot-nested-panic-test boot-panic-screen-test boot-screen-test \
    boot-screen-large-test boot-settings-test boot-cpu-max-test boot-double-free-test boot-double-kfree-test \
    boot-no-random-test boot-corrupt-link-test boot-bad-vfree-test boot-stress-test boot-invalid-opcode-test \
    boot-null-read-test boot-stack-overflow-test boot-idt-write-test boot-write-kern-test boot-write-ro-test \
    boot-exec-rodata-test boot-exec-stack-test boot-exec-kmalloc-test boot-exec-vmalloc-test boot-nokaslr-test boot-write-per-core-test boot-smp-test boot-mtrr-test boot-nr-cpus-test boot-nosmp-test \
    boot-nohpet-test boot-xapic-test boot-hpet-clock-test boot-pm-clock-test boot-nmi-test boot-nmi-panic-test boot-nested-nmi-test \
    boot-stop-test boot-stop-nmi-test boot-panic-stop-test boot-backtrace-test boot-panic-backtrace-test \
    boot-mce-poll-test boot-mce-panic-test boot-mce-twice-test boot-mce-intel-test boot-mce-broadcast-test \
    boot-mce-broadcast-panic-test boot-commands-test boot-noapictimer-test boot-noapictimer-smp-test \
    boot-noapictimer-pit-test boot-threads-test boot-thread-panic-test boot-thread-overflow-test boot-wake-test \
    boot-balance-test boot-slice-test boot-wake-stress-test boot-user-test boot-user-max-test boot-elf-test \
    boot-elf-norandmaps-test boot-user-pti-test boot-entry-debug-test boot-entry-debug-pti-test boot-speculation-test \
    boot-mitigations-off-test boot-patch-all-test boot-write-direct-map-test boot-no-avx-test \
    boot-ibrs-test boot-ibrs-pti-test boot-safe-return-test boot-safe-return-pti-test boot-zen2-return-test \
    boot-zen2-return-pti-test boot-untrain-test boot-ibpb-test
# QEMU's fullest CPU as a Kaby Lake, which has most of Intel's speculation flaws.
KABY_LAKE := max,vendor=GenuineIntel,family=6,model=142,stepping=9
boot-test_COMMAND_LINE := test-exit test-idle
boot-test_RUN := --expect "[    0.000000] ClowderOS, kernel Whisker $(VERSION) (clang " --expect "] Hello!" \
    --expect "[    0.000000] boot: serial console on COM1 at 115200 baud" \
    --expect "] boot: GDT: Linux's layout, kernel code 0x10, user code 0x33; TSS loaded" \
    --expect "] boot: IDT: 256 interrupt gates, each vector its own stub"     --expect " B a core; the boot core's copy reached through GS, checked" --expect "] boot: memory map: " \
    --expect "] boot: screen console: 160x50 cells of 8x16" --expect "] boot: early allocator: " \
    --expect "] boot: direct map: " --expect "] boot: kernel image: " --expect "] boot: screen mapped: " \
    --expect "] boot: page tables: " \
    --expect "] boot: page tables: switched; no-execute, write protection, global pages on" \
    --expect "] boot: page array: " --expect "] boot: loader memory: " --expect "] boot: buddy: " \
    --expect "] boot: page caches: a core holds up to " --expect " at a time; over 1 core" \
    --expect "] Memory: " --expect " reserved, 0K cma-reserved)" --expect "] Node 0, zone    DMA32 " \
    --expect "] random: ChaCha20 generator seeded from " --expect "] boot: slab: " \
    --expect "] boot: vmalloc area: 32 TiB, 1 mapping of the boot's taken over, 4004 KiB in use" \
    --expect "] boot: TLB: flushed a page at a time up to 33 pages, whole above; both checked" \
    --expect "] boot: vmalloc: 2 MiB pages where they fit, 4 KiB the rest; vzalloc, vfree and the purge checked; freed ranges wait for up to 8192 pages" \
    --expect "] boot: ioUnmap: a second mapping of the screen's page taken back, checked" \
    --expect "] boot: IST: \#DF, NMI, \#DB, \#MC each on its own 8 KiB stack, a guard page below it" \
    --expect "] boot: NMI: Linux's nested-NMI entry; an NMI let in by an IRET in the handler runs after it" \
    --expect "] mce: CPU 0: 10 banks, polled every 300 s" --reject "Machine Check" --reject "isolation" \
    --expect "] boot: read-only after init: 16 KiB write-protected, and " --expect " KiB of the kernel in the direct map" \
    --expect "] patch: " --expect " calls and jumps by pointer: retpolines" --expect " returns: plain" \
    --reject "CLAC and STAC" --reject "ITS's reach" \
    --expect "] ACPI: RSDP 0x" --expect " (v02 BOCHS )" --expect "] ACPI: XSDT 0x" --expect "] ACPI: FACP 0x" \
    --expect "] ACPI: DSDT 0x" --expect "] ACPI: FACS 0x" --expect "] ACPI: APIC 0x" \
    --expect "] ACPI: PM-Timer IO Port: 0x608" --reject "ACPI BIOS Warning" --reject "] ACPI: no " \
    --expect "] ACPI: HPET id: 0x8086a201 base: 0xfed00000" --expect "] hpet0: 3 comparators, 64-bit 100.000000 MHz counter" \
    --expect "] tsc: not invariant; trusted, as tsc=reliable says" \
    --expect "] tsc: Detected " --expect " MHz TSC, from the HPET" --expect "] clocksource: Switched to clocksource tsc" \
    --expect "] tsc: calibrated over the lowest of 3 windows of 50 ms" --reject "] tsc: CPUID 0x16 names" \
    --expect "] ACPI: Using ACPI (MADT) for SMP configuration information" \
    --expect "] CPU topo: Allowing 1 present CPUs plus 0 hotplug CPUs" --reject "MADT refused" \
    --expect "] boot: 8259: moved to vectors 0x30-0x3f, every line masked" \
    --expect "] x2apic enabled" --expect "] setup_percpu: NR_CPUS:8192 " \
    --expect "] APIC: Switched APIC routing to: physical x2apic" \
    --expect "] APIC: self-IPI on vector 0xf6 taken and ended" --reject "Spurious" --reject "APIC: Stale" \
    --reject "APIC error" --expect "] IOAPIC[0]: apic_id 0, version 32, address 0xfec00000, GSI 0-23" \
    --expect "] IOAPIC: COM1's IRQ 4 on GSI 4, vector 0x20 on CPU\#0, taken" --reject "Unable to reset IRR" \
    --reject "never came" --expect "] APIC: timer: one-shot, divide by 1, " --expect " MHz, measured against the TSC" \
    --expect "] timer: lapic on vector 0xec; an event 1 ms ahead fired " --reject "TSC deadline timer available" \
    --expect "] tsc: Refined TSC clocksource calibration: " --reject "kept the boot's" \
    --expect "] smp: Brought up 1 node, 1 CPU" --expect "] boot: test-idle: woken from halt by the timer after 15" \
    --expect "] boot: sched: swapper/0 the boot core's idle thread; threads on 16 KiB stacks, 2 freed ones kept a core" \
    --reject "] command: listening"
# Linux's nohpet: the TSC measured and refined against the PM timer, as on a machine without an HPET.
# Linux's noapictimer: no core's APIC timer, every core's events on the HPET's comparator 0, the idle wake from it; on 4
# cores the others' events come by the IPI on 0xec. Without QEMU's HPET, on the PIT.
BROADCAST_EXPECT := --expect "] Disabling APIC timer" --reject "APIC: timer: one-shot" --reject "TSC deadline timer available" \
    --expect "; others woken by 0xec" --expect "; an event 1 ms ahead fired " \
    --expect "] boot: test-idle: woken from halt by the timer after 15"
HPET_BROADCAST_EXPECT := $(BROADCAST_EXPECT) --expect "] timer: every core's events on the HPET's comparator 0, IRQ 0 on CPU " \
    --expect "] timer: hpet on vector 0x20;"
boot-noapictimer-test_COMMAND_LINE := test-exit test-idle noapictimer
boot-noapictimer-test_RUN := $(HPET_BROADCAST_EXPECT)
boot-noapictimer-smp-test_COMMAND_LINE := test-exit test-idle nolapic_timer
boot-noapictimer-smp-test_RUN := --smp 4 $(HPET_BROADCAST_EXPECT) --expect "] smp: Brought up 1 node, 4 CPUs" \
    --expect "] boot: timer: an event 1 ms ahead fired on each of 3 other cores"
boot-noapictimer-pit-test_COMMAND_LINE := test-exit test-idle noapictimer
boot-noapictimer-pit-test_RUN := --smp 4 --no-hpet $(BROADCAST_EXPECT) --reject "hpet0:" \
    --expect "] timer: every core's events on the PIT, a wait at most 27 ms, IRQ 0 on CPU " --expect "] timer: pit on vector 0x" \
    --expect "] boot: timer: an event 1 ms ahead fired on each of 3 other cores"
boot-nohpet-test_COMMAND_LINE := test-exit test-idle nohpet
boot-nohpet-test_RUN := --expect "] tsc: Detected " --expect " MHz TSC, from the PM timer" --reject "hpet0:" \
    --expect "] tsc: Refined TSC clocksource calibration: " --reject "kept the boot's"
# The xAPIC's page instead of x2APIC's MSRs, as on a Ryzen 1000 or 2000 or a DMAR opt-out, by Linux's nox2apic;
# the second core woken through the page's ICR.
boot-xapic-test_COMMAND_LINE := test-exit nox2apic
boot-xapic-test_RUN := --smp 2 --expect "] APIC: Switched APIC routing to: physical flat" \
    --expect "] APIC: self-IPI on vector 0xf6 taken and ended" --reject "x2apic enabled" --reject "Spurious" \
    --expect "] IOAPIC: COM1's IRQ 4 on GSI 4, vector 0x20 on CPU\#1, taken" \
    --expect "] smp: 1 core woken through the trampoline in " --expect "] smp: Brought up 1 node, 2 CPUs" \
    --reject "APIC never delivered" --reject "APIC delivery error" --reject "failed to report alive"
# QEMU's MADT with 4 CPUs and 4 hotplug slots, which QEMU lists disabled; debug shows Linux's debug lines too. Four
# packages of one core and two threads: the 4 present CPUs are 2 packages' threads, from Intel's leaf 0xb (QEMU's AMD
# CPUs warn of threads without topoext); each package's L3 by leaf 4, so 2 caches of one core each.
boot-smp-test_COMMAND_LINE := test-exit debug test-tsc-sync
boot-smp-test_RUN := --cpu Skylake-Client,+x2apic,-pcid,-tsc-deadline,-hle,-invpcid,-rtm,-xsavec \
    --smp 4,maxcpus=8,sockets=4,cores=1,threads=2 --expect "] ACPI: no legacy devices present" \
    --expect "] ACPI: LAPIC (acpi_id[0x03] lapic_id[0x03] enabled)" \
    --expect "] ACPI: LAPIC (acpi_id[0x07] lapic_id[0x07] disabled)" \
    --expect "] ACPI: LAPIC_NMI (acpi_id[0xff] dfl dfl lint[0x1])" \
    --expect "] ACPI: IOAPIC (id[0x00] address[0xfec00000] gsi_base[0])" \
    --expect "] ACPI: INT_SRC_OVR (bus 0 bus_irq 0 global_irq 2 dfl dfl)" \
    --expect "] ACPI: INT_SRC_OVR (bus 0 bus_irq 9 global_irq 9 high level)" \
    --expect "] CPU topo: Allowing 4 present CPUs plus 4 hotplug CPUs" \
    --expect "] setup_percpu: NR_CPUS:8192 nr_cpumask_bits:4 nr_cpu_ids:4 nr_node_ids:1" \
    --expect "] CPU topo: Max. logical packages:   2" --expect "] CPU topo: Max. threads per core:   2" \
    --expect "] sched: 4 CPUs online; cores: 2, last-level caches: 2" \
    --expect "] CPU topo: Num. cores per package:     1" --expect "] CPU topo: Num. threads per package:   2" \
    --reject "Firmware Bug" --reject "MTRRs disabled" \
    --expect "] smp: trampoline: code at 0x" --expect "] smp: 3 cores woken through the trampoline in " \
    --expect " us, each through its own GS; 0 left asleep" \
    --expect "] boot: loader memory: " --expect " at a time; over 4 cores" \
    --expect "] smp: Bringing up secondary CPUs ..." \
    --expect "] mce: CPU 1: 10 banks" --expect "] mce: CPU 2: 10 banks" --expect "] mce: CPU 3: 10 banks" \
    --expect "] smpboot: x86: Booting SMP configuration:" --expect "] .... node  \#0, CPUs:      \#1 \#2 \#3" \
    --expect "] smp: Brought up 1 node, 4 CPUs" \
    --expect "] boot: slab: 3 other cores filled their magazines and emptied them when asked, none left" \
    --expect "] boot: TLB: flushes reach the other cores by the call-function interrupt" \
    --expect "] boot: TLB: a remapped page seen anew on 4 cores after a flush of one page, and of all" \
    --expect "] boot: vmalloc: 3 buffers freed in the other cores' interrupt handlers waited, then one purge gave them back" \
    --expect "] boot: random: reseeded; all 4 cores took the new key on their next use" \
    --expect "] boot: timer: an event 1 ms ahead fired on each of 3 other cores" \
    --reject "failed to report alive" --reject "never came" \
    --reject "do_boot_cpu failed" --reject "APIC never delivered" --reject "APIC delivery error" \
    --expect "] IOAPIC: COM1's IRQ 4 on GSI 4, vector 0x20 on CPU\#1, taken" \
    --expect "] TSC synchronization [CPU\#0 -> CPU\#1]: passed" --expect "] TSC synchronization [CPU\#0 -> CPU\#2]: passed" \
    --expect "] TSC synchronization [CPU\#0 -> CPU\#3]: passed" --reject "TSC warp" --reject "never answered" \
    --reject "APIC: Stale" --reject "Spurious" --reject "APIC error"
# Linux's mtrr=debug prints the boot core's MTRRs as OVMF set them. QEMU's INIT zeroes a core's MTRRs (its
# x86_cpu_reset_hold; the SDM says INIT keeps them), so every woken core differs in all three kinds: each copy mends
# it, a second copy finds nothing left, and Linux's warning follows once all are up.
boot-mtrr-test_COMMAND_LINE := test-exit mtrr=debug test-mtrr-check
boot-mtrr-test_RUN := --smp 3 --expect "] MTRR default type: write-back" --expect "] MTRR fixed ranges enabled:" \
    --expect "]   00000-9FFFF write-back" --expect "] MTRR variable ranges enabled:" \
    --expect "] mtrr: test-mtrr-check: CPU\#1 matches the boot core's" \
    --expect "] mtrr: test-mtrr-check: CPU\#2 matches the boot core's" --reject "still differs" \
    --expect "] mtrr: your CPUs had inconsistent fixed MTRR settings" \
    --expect "] mtrr: your CPUs had inconsistent variable MTRR settings" \
    --expect "] mtrr: your CPUs had inconsistent MTRRdefType settings" \
    --expect "] mtrr: probably your BIOS does not setup all CPUs." --expect "] mtrr: corrected configuration." \
    --reject "MTRRs disabled" --reject "SYSCFG" --expect "] smp: Brought up 1 node, 3 CPUs"
# nr_cpus=2 on 4 cores: room for 2, the others ignored, as Linux, and sent INIT.
boot-nr-cpus-test_COMMAND_LINE := test-exit nr_cpus=2
boot-nr-cpus-test_RUN := --smp 4 --expect "] CPU topo: CPU limit of 2 reached. Ignoring further CPUs" \
    --expect "] setup_percpu: NR_CPUS:8192 nr_cpumask_bits:2 nr_cpu_ids:2 nr_node_ids:1" \
    --expect "] smp: 1 core woken through the trampoline in " --expect " us, each through its own GS; 0 left asleep" \
    --expect "] boot: loader memory: " --expect "] .... node  \#0, CPUs:      \#1" \
    --expect "] smp: Brought up 1 node, 2 CPUs" --reject "failed to report alive" --reject "never came"
# Commands typed over COM1 on 2 cores, each sent once the reply before it is in the log: memory's lines after the
# command, a setting's value, an unknown command and arguments to one taking none refused, help, a reseed, then quit
# ends the boot. The kernel waits listening, so without quit the run times out and fails. boot-test rejects the
# listening line: off by default.
boot-commands-test_COMMAND_LINE := test-exit serial_commands
boot-commands-test_RUN := --smp 2 --serial-when "] command: listening on COM1, IRQ 4 on CPU\#" "memory" \
    --expect-in-order "] command: > memory" --expect-in-order "] Node 0, zone    DMA32 " \
    --serial-when "] Node 0, zone    DMA32 " "settings serial-commands" \
    --expect-in-order "] command: serial_commands=Y" \
    --serial-when "] command: serial_commands=Y" "nosuch" \
    --expect-in-order "] command: > nosuch" --expect-in-order "] command: unknown; help lists the commands" \
    --serial-when "] command: unknown; help lists" "memory now" \
    --expect-in-order "] command: refused: this command takes no arguments" \
    --serial-when "] command: refused: this command" "help" \
    --expect-in-order "] command: settings [name]: every setting's value, or one's" \
    --expect-in-order "] command: quit: ends QEMU, under test-exit" \
    --serial-when "] command: quit: ends QEMU" "random" --expect-in-order "] command: random: reseeded, generation " \
    --serial-when "] command: random: reseeded" "quit" --expect-in-order "] command: quit: QEMU ends"
# nosmp on 2 cores: room for both, as Linux's nr_cpu_ids, the other never woken, sent INIT.
boot-nosmp-test_COMMAND_LINE := test-exit nosmp
boot-nosmp-test_RUN := --smp 2 --expect "] setup_percpu: NR_CPUS:8192 nr_cpumask_bits:2 nr_cpu_ids:2 nr_node_ids:1" \
    --expect "] smp: 0 cores woken through the trampoline in " --expect " us, each through its own GS; 1 left asleep" \
    --expect "] boot: loader memory: " --expect "] smp: Brought up 1 node, 1 CPU" --reject "Booting SMP"
# QEMU's fullest CPU, with what its default lacks: 1 GiB pages, SMEP, SMAP, UMIP, so the kernel's paths for them run.
boot-cpu-max-test_COMMAND_LINE := test-exit
boot-cpu-max-test_RUN := --cpu max --expect ", pages up to 1 GiB" --expect " places in the code: CLAC and STAC" \
    --expect "] boot: page tables: switched; no-execute, write protection, global pages, SMEP, SMAP, UMIP on"
# A Zen 4 that does not say it is QEMU's, so the kernel tries the MSR command that tells SRSO's microcode: QEMU takes
# any, so safe RET is chosen whole, while its microcode revision is too old for TSA (docs/architecture/speculation.md).
boot-speculation-test_COMMAND_LINE := test-exit spec_store_bypass_disable=off
boot-speculation-test_RUN := --cpu max,family=25,model=97,stepping=2,-hypervisor \
    --expect "] speculation: defences chosen for this CPU" \
    --reject "VERW before" \
    --expect " places in the code: CLAC and STAC, LFENCE where swapgs is skipped" --reject "LFENCE after swapgs" \
    --expect "] Speculative Return Stack Overflow: Mitigation: Safe RET" \
    --expect "] Speculative Store Bypass: Vulnerable" \
    --expect "] Transient Scheduler Attacks: Vulnerable: No microcode" --reject "] MDS: " --reject "] RETBleed: "
# mitigations=off on the fullest CPU: no LFENCE patched in, CLAC and STAC still. The one boot whose thread switches jump
# over the return predictor's fill, so threads and a program run.
boot-mitigations-off-test_COMMAND_LINE := test-exit test-threads test-preempt test-user mitigations=off
boot-mitigations-off-test_RUN := --smp 2 --cpu max --reject "LFENCE " \
    --expect " places in the code: CLAC and STAC, return fill skipped" --expect " calls and jumps by pointer: plain" \
    --expect "] test-threads: 3 threads, 3 turns each, exited, freed; 2 of 3 stacks cached" \
    --expect "] test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)"
# A Kaby Lake that does not say it is QEMU's, without GDS's microcode: AVX turned off in its place, x87 and SSE left.
boot-no-avx-test_COMMAND_LINE := test-exit test-user gather_data_sampling=force
boot-no-avx-test_RUN := --smp 2 --cpu $(KABY_LAKE),-hypervisor \
    --expect "x86/fpu: Enabled xstate features 0x3, context size is 576 bytes" \
    --expect "] GDS: Mitigation: AVX disabled, no microcode"
# A Kaby Lake without page-table isolation, the one case wanting both LFENCEs: every place patched, user code run. The
# count is whole, so a way to user mode losing its VERW shows. And the defences between programs, on a register QEMU
# stores and programs can read (docs/architecture/between-programs.md), written at each thread switch; in boot-ibrs-test
# on the way to user mode.
WISHES_RUN := --expect "] test-wishes: registers as each thread wished; guesses dropped between programs only where one asked"
boot-patch-all-test_COMMAND_LINE := test-exit test-user test-wishes pti=off spectre_v2=retpoline,lfence
boot-patch-all-test_RUN := --smp 2 --cpu $(KABY_LAKE) --expect "] speculation: VERW before a core idles" $(WISHES_RUN) \
    --expect " calls and jumps by pointer: behind an LFENCE" \
    --expect "] patch: 25 places in the code: CLAC and STAC, LFENCE after swapgs, LFENCE where swapgs is skipped, VERW before user mode, branch history cleared"
# IBRS at entry and exit, both sets of entries, on a register QEMU stores and programs can read: on in the kernel
# however it was entered, off in user mode (docs/architecture/speculation.md). The count is whole: an entry or exit
# losing its place shows.
IBRS_RUN = --smp 2 --cpu $(KABY_LAKE) --expect ", IBRS at entry and exit" --reject " kept SPEC_CTRL at " \
    --expect "] test-user: IBRS on in system calls, interrupts and NMIs, off in user mode, on a stand-in register"
boot-ibrs-test_COMMAND_LINE := test-exit test-user test-ibrs test-wishes pti=off spectre_v2=retpoline,lfence
boot-ibrs-test_RUN = $(IBRS_RUN) $(WISHES_RUN) --expect "] patch: 43 places in the code: "
# And ITS's defence, which no CPU of QEMU's has: calls by pointer, plain as IBRS is there, and returns moved.
boot-ibrs-pti-test_COMMAND_LINE := test-exit test-user test-ibrs pti=on indirect_target_selection=force
boot-ibrs-pti-test_RUN = $(IBRS_RUN) --expect "] ITS: Mitigation: Aligned branch/return thunks" \
    --expect " by pointer: plain, " --expect " returns: plain, " --expect " moved out of ITS's reach" \
    --expect "] test-user: NMIs at a program making calls: enough at the entry's start and the exit's end, on its own table; "
# Safe RET, both sets of entries, programs and threads running on it, interrupts and NMIs put at both of the safe
# return's instructions (docs/architecture/safe-return.md): a Zen 4, then a Zen 3 with isolation. The count is whole: an
# entry losing its untraining or its fix-up shows. QEMU names no Automatic IBRS, so both have retpolines, which return by
# it too.
RETURNS_RUN = --expect ", returns untrained" \
    --expect "] test-threads: 3 threads, 3 turns each, exited, freed; 2 of 3 stacks cached" \
    --expect "] test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)"
SAFE_RETURN_RUN = $(RETURNS_RUN) --expect "] patch: 32 places in the code: " \
    --expect "] test-safe-return: an interrupt and an NMI at each of its instructions, each return finished"
boot-safe-return-test_COMMAND_LINE := test-exit test-safe-return test-threads test-user
boot-safe-return-test_RUN = $(SAFE_RETURN_RUN) --smp 2 --cpu max,family=25,model=97,stepping=2 \
    --expect " returns: safe RET, Zen 3 and 4's, by safeReturn+0x10410b/"
boot-safe-return-pti-test_COMMAND_LINE := test-exit test-safe-return test-threads test-user pti=on
boot-safe-return-pti-test_RUN = $(SAFE_RETURN_RUN) --smp 2 --cpu max,family=25,model=33,stepping=0 \
    --expect " returns: safe RET, Zen 3 and 4's" --expect " calls and jumps by pointer: retpolines"
# The same on a Zen 2 with two threads a core, whose safe RET is another.
ZEN_2 := max,family=23,model=113,stepping=0,topoext=on
boot-zen2-return-test_COMMAND_LINE := test-exit test-safe-return test-threads test-user
boot-zen2-return-test_RUN = $(SAFE_RETURN_RUN) --smp 2,threads=2 --cpu $(ZEN_2) \
    --expect " returns: safe RET, Zen 1 and 2's, by zen2ReturnThunk+0x0/"
boot-zen2-return-pti-test_COMMAND_LINE := test-exit test-safe-return test-threads test-user pti=on
boot-zen2-return-pti-test_RUN = $(SAFE_RETURN_RUN) --smp 2,threads=2 --cpu $(ZEN_2) \
    --expect " returns: safe RET, Zen 1 and 2's"
# One thread a core: SRSO is no threat, Retbleed's untraining alone, with no fix-up. It does not say it is QEMU's, so
# Zen 2's switch is written, which QEMU ignores.
boot-untrain-test_COMMAND_LINE := test-exit test-threads test-user
boot-untrain-test_RUN = $(RETURNS_RUN) --smp 2,threads=1 --cpu $(ZEN_2),-hypervisor \
    --expect "] patch: 24 places in the code: " \
    --expect " returns: untrained return thunk, by retbleedReturn+0x0/"
# IBPB at each entry, asked for: a Zen 4 not saying it is QEMU's, so SRSO's microcode is found by trying it.
boot-ibpb-test_COMMAND_LINE := test-exit test-threads test-user spec_rstack_overflow=ibpb
boot-ibpb-test_RUN = --smp 2 --cpu max,family=25,model=97,stepping=2,-hypervisor --reject ", returns untrained" \
    --expect "] patch: 24 places in the code: " --expect ", IBPB at entry" --expect " returns: plain" \
    --expect "] test-threads: 3 threads, 3 turns each, exited, freed; 2 of 3 stacks cached" \
    --expect "] test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)"
# The screen read back from QEMU's picture: lines at three levels, each in its colour; yellow's red and blue differ,
# so swapped channels fail too. The kernel waits, so the runner takes the picture and closes QEMU. Memory's stats,
# phase 2's milestone, are on it: the boot line's start and end, and the low pool's line. The test runs right after
# memory starts, so later systems' lines never push the banner off; ACPI's lines come before memory's (Linux's
# order), so the screen is 1280x1024, 64 rows of the same font, to keep the banner on it.
boot-screen-test_COMMAND_LINE := test-screen
boot-screen-test_RUN := --screen 1280x1024 --screen-when "] boot: test-screen: drawn" \
    --expect-screen "[    0.000000] ClowderOS, kernel Whisker $(VERSION) (clang " \
    --expect-screen "\#ffffff [    0.000000] Hello!" \
    --expect-screen "[    0.000000] boot: screen console: 160x64 cells of 8x16" \
    --expect-screen "\#c8c8c8 ] Memory: " --expect-screen " reserved, 0K cma-reserved)" \
    --expect-screen "] Node 0, zone    DMA32 " \
    --expect-screen "\#d94f4f boot: test-screen: an error, in red" \
    --expect-screen "\#e0b846 boot: test-screen: a warning, in yellow" \
    --expect-screen "\#c8c8c8 boot: test-screen: information, in grey" \
    --expect-screen "test-screen: æøå ÆØÅ ╔═╗│┼░▓"
# The same on a big screen, which takes the 16x32 font (docs/architecture/console.md).
boot-screen-large-test_COMMAND_LINE := test-screen
boot-screen-large-test_RUN := --screen 2560x1440 --screen-when "] boot: test-screen: drawn" \
    --expect-screen "[    0.000000] boot: screen console: 160x45 cells of 16x32" \
    --expect-screen "\#e0b846 boot: test-screen: a warning, in yellow" \
    --expect-screen "test-screen: æøå ÆØÅ ╔═╗│┼░▓"
# Settings from the command line, as Linux takes them: a refused value in Linux's words, the unknown words listed for
# init, and a font chosen against Linux's rule (8x16 on 1280x800).
boot-settings-test_COMMAND_LINE := test-exit loglevel=abc console.font=16x32 acpi=rsdt single x=1
boot-settings-test_RUN := --expect "] Booting kernel: \`abc' invalid for parameter \`loglevel'" \
    --expect "] Unknown kernel command line parameters \"single x=1\", will be passed to user space." \
    --expect "] boot: screen console: 80x25 cells of 16x32" --expect "] ACPI: RSDT 0x" --reject "] ACPI: XSDT 0x"
# A panic on purpose, two calls deep, so the call stack shows two of the kernel's frames.
boot-panic-test_COMMAND_LINE := test-exit test-panic
boot-panic-test_RUN := --want panicked --expect "] Kernel panic - not syncing: test-panic on the command line" \
    --expect "( o.o )" --expect "] Call trace:" --expect "]  \#0 ffffffff" --expect " runPanicTests+0x" \
    --expect "]  \#1 ffffffff" --expect " kernelMainOnOwnStack+0x" --expect "]  \#2 ffffffff" \
    --expect " kernelMain+0x" --expect "] Kernel Offset: 0x" --reject "] Kernel Offset: 0x0 " \
    --expect "] ---[ end Kernel panic - not syncing: test-panic on the command line ]---"
# The panic screen read back: the title, the reason and the call stack's first line. Without test-exit the kernel
# halts after the panic, so the runner takes the picture once the end line is on the serial port, which comes after
# the panic screen is drawn.
boot-panic-screen-test_COMMAND_LINE := test-panic
boot-panic-screen-test_RUN := --screen-when "] ---[ end Kernel panic" \
    --expect-screen "\#ff6e6e KERNEL PANIC!" \
    --expect-screen "\#ffffff test-panic on the command line" \
    --expect-screen "\#ff6e6e ] Call trace:"
# ud2 on purpose: the interrupt table catches the invalid opcode; Linux's oops lines, RIP in the faulting function,
# the code around it with ud2's bytes (0f 0b) at RIP, then the panic, its call stack from the faulting function's
# caller: never through the entry's common path or the handler, as a walk from the handler's own frame would be.
boot-invalid-opcode-test_COMMAND_LINE := test-exit test-invalid-opcode
boot-invalid-opcode-test_RUN := --want panicked --expect "] Oops: invalid opcode: 0000 [\#1]" \
    --expect "] RIP: 0010:runPanicTests+0x" --expect " <0f> 0b " --expect "] RSP: 0018:" \
    --expect "] CS:  0010 DS: 0000 ES: 0000 CR0: " --expect "] Kernel panic - not syncing: Fatal exception" \
    --expect "]  \#0 ffffffff" --expect " kernelMainOnOwnStack+0x" --reject " interruptCommon+" \
    --reject " interruptDispatch+"
# An NMI from QEMU's monitor (through LINT1) once the boot waits for it: nothing claims it, port 0x61 names no reason
# (its other bits vary), so Linux's two lines, copied to the log once the NMI returned; the boot goes on. With
# unknown_nmi_panic, Linux's panic. A nested NMI: the handler's IRET lets a second in, which runs after it.
boot-nmi-test_COMMAND_LINE := test-exit test-nmi-wait
NMI_RUN := --monitor-when "] boot: test-nmi-wait: waiting for an NMI" nmi \
    --expect "] Uhhuh. NMI received for unknown reason " --expect " on CPU 0."
boot-nmi-test_RUN := $(NMI_RUN) --expect "] Dazed and confused, but trying to continue" \
    --expect "] boot: test-nmi-wait: an NMI taken, the boot goes on"
boot-nmi-panic-test_COMMAND_LINE := test-exit test-nmi-wait unknown_nmi_panic
boot-nmi-panic-test_RUN := $(NMI_RUN) --want panicked --expect "] Kernel panic - not syncing: NMI: Not continuing" \
    --reject "Dazed and confused"
boot-nested-nmi-test_COMMAND_LINE := test-exit test-nested-nmi
boot-nested-nmi-test_RUN := --reject "Uhhuh" \
    --expect "] boot: test-nested-nmi: a second NMI came inside the first and ran after it, never inside"
# Stopping the other cores as a panic does (src/smp/stop.h): halted cores take the stop vector; CPU 1 stuck with
# interrupts off takes only the NMI after Linux's second, which the stop's own NMI handler claims (no "Uhhuh").
boot-stop-test_COMMAND_LINE := test-exit test-stop
boot-stop-test_RUN := --smp 4 --expect "] smp: Brought up 1 node, 4 CPUs" \
    --expect "] boot: test-stop: 1 of 4 cores online after the stop, no NMI needed"
boot-stop-nmi-test_COMMAND_LINE := test-exit test-stop test-stop-deaf
STOP_DEAF_RUN := --smp 4 --expect "] boot: test-stop-deaf: CPU 1 spins with interrupts off" --reject "Uhhuh"
boot-stop-nmi-test_RUN := $(STOP_DEAF_RUN) --expect "] boot: test-stop: 1 of 4 cores online after the stop, some by NMI"
boot-panic-stop-test_COMMAND_LINE := test-exit test-panic test-stop-deaf
boot-panic-stop-test_RUN := $(STOP_DEAF_RUN) --want panicked --expect "]  \#1 " \
    --expect "] Shutting down cpus with NMI" \
    --expect "] ---[ end Kernel panic - not syncing: test-panic on the command line ]---"
# NMI backtraces of every core (src/smp/backtrace.h), in Linux's order: the asking core's own, the line naming the
# others, theirs. CPU 1, stuck with interrupts off, never copies its own: the asking core does. The other two idle,
# skipped unless halted elsewhere, so only their first line is expected, in any order after the line naming them.
BACKTRACE_NAMED := "] Sending NMI from CPU 0 to CPUs 1-3:"
BACKTRACE_RUN := $(STOP_DEAF_RUN) --expect-before $(BACKTRACE_NAMED) "] NMI backtrace for cpu 2" \
    --expect-before $(BACKTRACE_NAMED) "] NMI backtrace for cpu 3" --expect "skipped: idling at cpuWaitForInterrupt+" \
    --reject "After 10 seconds" --reject "log lines dropped"
boot-backtrace-test_COMMAND_LINE := test-exit test-stop-deaf test-backtrace
boot-backtrace-test_RUN := $(BACKTRACE_RUN) --expect-in-order "] NMI backtrace for cpu 0" \
    --expect-in-order "] Call trace:" --expect-in-order "] Sending NMI from CPU 0 to CPUs 1-3:" \
    --expect-in-order "] NMI backtrace for cpu 1" --expect-in-order "] RIP: 0010:stopDeafExpire+" \
    --expect-in-order "]  \#0 " --expect-in-order "] boot: test-backtrace: every core asked"
# The same in a panic with panic_sys_info=all_bt: Linux's order, the other cores' backtraces after the call trace and
# before the stop's NMI line, though taken before the stop.
boot-panic-backtrace-test_COMMAND_LINE := test-exit test-panic test-stop-deaf panic_sys_info=all_bt
boot-panic-backtrace-test_RUN := $(BACKTRACE_RUN) --want panicked \
    --expect-in-order "] Kernel panic - not syncing: test-panic on the command line" \
    --expect-in-order "] Call trace:" --expect-in-order "]  \#1 " \
    --expect-in-order "] Sending NMI from CPU 0 to CPUs 1-3:" --expect-in-order "] NMI backtrace for cpu 1" \
    --expect-in-order "] RIP: 0010:stopDeafExpire+" --expect-in-order "] Shutting down cpus with NMI" \
    --expect-in-order "] ---[ end Kernel panic - not syncing: test-panic on the command line ]---"
# A corrected error QEMU's monitor writes into bank 1 (VAL and EN) once the boot waits: no interrupt, so the poll,
# every second here, finds it and prints Linux's lines (qemu64 is AMD: no mcelog hint).
boot-mce-poll-test_COMMAND_LINE := test-exit test-mce-wait mce.check_interval=1
boot-mce-poll-test_RUN := --monitor-when "] boot: test-mce-wait: waiting for a machine check" \
    "mce 0 1 0x9000000000000000 0 0 0" --expect "] mce: CPU 0: 10 banks, polled every 1 s" \
    --expect "] mce: [Hardware Error]: Machine check events logged" \
    --expect "] mce: [Hardware Error]: CPU 0: Machine Check: 0 Bank 1: 9000000000000000" \
    --expect "] mce: [Hardware Error]: TSC 0 " --expect "] mce: [Hardware Error]: PROCESSOR 2:" \
    --reject "mcelog" --expect "] boot: test-mce-wait: the banks' error logged, the boot goes on"
# An uncorrected error with PCC in bank 3, RIPV and MCIP in MCG_STATUS, raising an #MC: AMD's #MC is the core's own,
# so Linux's "Fatal local machine check", the record and why printed before the panic; RIP named, !INEXACT! without
# EIPV.
boot-mce-panic-test_COMMAND_LINE := test-exit test-mce-wait
boot-mce-panic-test_RUN := --monitor-when "] boot: test-mce-wait: waiting for a machine check" \
    "mce 0 3 0xb200000000000000 5 0 0" --want panicked \
    --expect "] mce: [Hardware Error]: CPU 0: Machine Check Exception: 5 Bank 3: b200000000000000" \
    --expect "] mce: [Hardware Error]: RIP !INEXACT! 10:<" \
    --expect "] mce: [Hardware Error]: Machine check: Processor Context Corrupt" \
    --expect "] Kernel panic - not syncing: Fatal local machine check"
# Two deferred errors (VAL, UC, EN, S and AMD's DEFERRED), each raising an #MC: graded deferred, left for the poll;
# QEMU shuts the core down on an #MC while MCIP is set, so the second surviving shows the first cleared it.
MCE_DEFERRED := 0xb100100000000000 7 0 0
boot-mce-twice-test_COMMAND_LINE := test-exit test-mce-twice
boot-mce-twice-test_RUN := \
    --monitor-when "] boot: test-mce-twice: waiting for a machine check" "mce 0 1 $(MCE_DEFERRED)" \
    --monitor-when "] boot: test-mce-twice: one survived" "mce 0 2 $(MCE_DEFERRED)" \
    --expect "] boot: test-mce-twice: a second survived: MCIP was cleared" --reject "Machine Check"
# On an Intel CPU, an action-optional error (VAL, UC, EN, S, an unknown code): Intel's #MC is broadcast, the lone
# core its own Monarch; the record printed by irq work once the #MC has returned, the poll off.
# Skylake without the features QEMU's software CPU lacks, which it would warn about.
boot-mce-intel-test_COMMAND_LINE := test-exit test-mce-wait mce.check_interval=0
boot-mce-intel-test_RUN := --cpu Skylake-Client,+x2apic,-pcid,-tsc-deadline,-hle,-invpcid,-rtm,-xsavec \
    --monitor-when "] boot: test-mce-wait: waiting for a machine check" "mce 0 1 0xb100000000000000 7 0 0" \
    --expect "] page-table isolation: programs run on a table of their own, " --reject "page tables isolation: force" \
    --expect "] mce: CPU 0: 10 banks, not polled" \
    --expect "] mce: [Hardware Error]: CPU 0: Machine Check Exception: 7 Bank 1: b100000000000000" \
    --expect "] mce: [Hardware Error]: RIP 10:<" --expect "] mce: [Hardware Error]: PROCESSOR 0:" \
    --expect "] mce: [Hardware Error]: Run the above through 'mcelog --ascii'" \
    --expect "] boot: test-mce-wait: the banks' error logged, the boot goes on"
# QEMU's broadcast (mce -b) on four Intel cores: CPU 0 gets the error, the others bank 1 with VAL and UC alone, not
# signalled, so theirs is no record. Every core meets (src/mce/rendezvous.c): the action-optional error goes on; with
# PCC, the Monarch, whichever core it is, panics once, with CPU 0's record, the others waiting for its panic.
MCE_BROADCAST_RUN := --smp 4 --cpu Skylake-Client,+x2apic,-pcid,-tsc-deadline,-hle,-invpcid,-rtm,-xsavec \
    --reject "CPU 1: Machine Check" --reject "CPU 2: Machine Check" --reject "CPU 3: Machine Check" \
    --reject "Timeout:" --reject "Panicing machine check CPU died"
boot-mce-broadcast-test_COMMAND_LINE := test-exit test-mce-wait mce.check_interval=0
boot-mce-broadcast-test_RUN := $(MCE_BROADCAST_RUN) \
    --monitor-when "] boot: test-mce-wait: waiting for a machine check" "mce -b 0 1 0xb100000000000000 7 0 0" \
    --expect "] mce: [Hardware Error]: CPU 0: Machine Check Exception: 7 Bank 1: b100000000000000" \
    --expect "] boot: test-mce-wait: the banks' error logged, the boot goes on"
boot-mce-broadcast-panic-test_COMMAND_LINE := test-exit test-mce-wait
boot-mce-broadcast-panic-test_RUN := $(MCE_BROADCAST_RUN) --want panicked \
    --monitor-when "] boot: test-mce-wait: waiting for a machine check" "mce -b 0 3 0xb200000000000000 5 0 0" \
    --expect-in-order "] mce: [Hardware Error]: CPU 0: Machine Check Exception: 5 Bank 3: b200000000000000" \
    --expect-in-order "] mce: [Hardware Error]: Machine check: Processor context corrupt" \
    --expect-in-order "] Kernel panic - not syncing: Fatal machine check" --reject "Fatal machine check from" \
    --reject "Fatal local machine check" --reject "on current CPU"
# Endless recursion into the boot stack's guard page: the CPU cannot push the #PF's frame and raises a #DF, which
# runs on its IST stack and names the stack that overflowed, Linux's words. Without the IST, the machine resets.
# Threads on the boot core (docs/architecture/sched.md): taking turns, exiting, their stacks cached; then two that
# never yield, preempted by the slice's timer; on 2 cores, so the other adopts its idle thread too and the slice is
# 1.4 ms.
boot-threads-test_COMMAND_LINE := test-exit test-threads test-preempt test-spaces
boot-threads-test_RUN := --smp 2 --expect "] smp: Brought up 1 node, 2 CPUs" \
    --expect "] test-threads: 3 threads, 3 turns each, exited, freed; 2 of 3 stacks cached" \
    --expect "] test-preempt: 2 threads never yielding took " --expect " ms of 1400 us slices" \
    --expect "] test-preempt: none while a spinlock was held; the slice's timer disarmed after" \
    --expect "] test-spaces: CPU 1 ran in each space's tables, a kernel thread after each in the one loaded" \
    --expect "] test-spaces: each freed at its last user's put, though CPU 1 had it loaded, CPU 1 sent to the kernel's" \
    --expect "] test-spaces: a page replaced while CPU 1 ran the other space was read anew" \
    --expect "] test-spaces: an unmap freeing tables here called CPU 1, lazy in the space, off it"
# A user program on CPU 1 (init/user_tests.h): its unknown calls logged, as Linux does not, so a program's first
# missing call shows.
boot-user-test_COMMAND_LINE := test-exit test-user
boot-user-test_RUN := --smp 2 --expect "] test-user: system call 9999 (no such call) not implemented" \
    --expect "] test-user: system call -1 (no such call) not implemented" \
    --expect "] test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)" \
    --expect "] x86/fpu: x87 FPU will use FXSAVE" \
    --expect "] test-user: two threads kept their vector registers and MXCSR over 1000 turns each on one core" \
    --expect "] test-user: a new thread starts with FCW 0x37f and MXCSR 0x1f80, before and after others ran" \
    --expect "] NMI backtrace for cpu 1" --expect "] RIP: 0033:0x4000" \
    --expect "] test-user: two threads kept their selectors and FS and GS bases over 1000 turns each, FSGSBASE off" \
    --expect "] test-user: a spinner never entering the kernel was preempted on CPU 1, an NMI taken in user mode" \
    --expect "] trap invalid opcode ip:400000 sp:7ffffffff000 error:0" \
    --expect "] general protection fault ip:400000 sp:7ffffffff000 error:0" \
    --expect "] test-user[" --expect "]: segfault at ffff" \
    --expect " ip 0000000000400000 sp 00007ffffffff000 error 5 likely on CPU 1" \
    --expect "] trap int3 ip:400001 sp:7ffffffff000 error:0" \
    --expect "] trap debug ip:400001 sp:7ffffffff000 error:0" \
    --expect "] trap divide error ip:400000 sp:7ffffffff000 error:0" \
    --expect "] test-user: 6 faulting programs ended by Linux's signals, the kernel unharmed" \
    --expect "] test-user: copies from user memory: whole; 8 of 16 bytes before an unmapped page, the rest zeroed" \
    --expect "] test-user: none from an unmapped page or the kernel's data" \
    --expect "] test-user: tty writes over a page's end: a whole chunk before a fault, -EFAULT for one in the first"
# The same programs on QEMU's fullest CPU, with XSAVE and AVX: the vector registers saved by XSAVEOPT in the standard
# format, the upper halves of the YMM registers kept too. QEMU's software CPU has neither XSAVEC nor XSAVES, so the
# compacted format runs only on real machines. Its CPU has SMAP, so user copies run between STAC and CLAC.
boot-user-max-test_COMMAND_LINE := test-exit test-user
boot-user-max-test_RUN := --smp 2 --cpu max \
    --expect "] x86/fpu: Enabled xstate features 0x7, context size is 832 bytes, using 'standard' format." \
    --expect ", SMEP, SMAP, UMIP on" \
    --expect "] test-user: two threads kept their selectors and FS and GS bases over 1000 turns each, FSGSBASE on" \
    --expect "] test-user: the spinner's GS base, a kernel address, kept through it" \
    --expect "] test-user: two threads kept their vector registers and MXCSR over 1000 turns each on one core" \
    --expect "] test-user: a new thread starts with FCW 0x37f and MXCSR 0x1f80, before and after others ran" \
    --expect "] test-user: 6 faulting programs ended by Linux's signals, the kernel unharmed" \
    --expect "] test-user: copies from user memory: whole; 8 of 16 bytes before an unmapped page, the rest zeroed" \
    --expect "] test-user: none from an unmapped page or the kernel's data" \
    --expect "] test-user: tty writes over a page's end: a whole chunk before a fault, -EFAULT for one in the first"
# The same with page-table isolation, so every entry and exit switches tables: the calls, faults, preemption and NMIs,
# some where the kernel's code runs on the program's table. With SMAP, whose flag the entries may read only after the
# switch. A Kaby Lake, so VERW reads its word on the program's table.
boot-user-pti-test_COMMAND_LINE := test-exit test-user pti=on spectre_v2=retpoline,lfence
boot-user-pti-test_RUN := --smp 2 --cpu $(KABY_LAKE) --expect ", VERW before user mode, branch history cleared" \
    --expect "] page-table isolation: programs run on a table of their own, " \
    --expect "] test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)" \
    --expect "] test-user: the spinner's GS base, a kernel address, kept through it" \
    --expect "] test-user: NMIs at a program making calls: enough at the entry's start and the exit's end, on its own table; " \
    --expect "]: segfault at ffff" \
    --expect " ip 0000000000400000 sp 00007ffffffff000 error 5 likely on CPU 1" \
    --expect "] test-user: 6 faulting programs ended by Linux's signals, the kernel unharmed" \
    --expect "] test-user: none from an unmapped page or the kernel's data"
# A #DB on the syscall entry's first instruction, the user's GS and stack loaded, with isolation the program's table
# too: reported as any kernel fault, RIP there. An entry trusting either would fault again or reset the machine.
ENTRY_DEBUG_RUN := --smp 2 --want panicked --expect "] Oops: debug: 0000 [\#1]" \
    --expect "] Kernel panic - not syncing: Fatal exception" --reject "test-entry-debug: FAIL"
boot-entry-debug-test_COMMAND_LINE := test-exit test-entry-debug
boot-entry-debug-test_RUN := $(ENTRY_DEBUG_RUN) --expect "] RIP: 0010:syscallEntry+0x0/"
boot-entry-debug-pti-test_COMMAND_LINE := test-exit test-entry-debug test-ibrs pti=on
boot-entry-debug-pti-test_RUN := $(ENTRY_DEBUG_RUN) --expect "] RIP: 0010:syscallEntryIsolated+0x0/"
# A Linux program built by Clang (tests/programs/stack_check.c), handed over by Limine, loaded by the kernel and run on
# CPU 1 (init/user_tests.h): as a static program, then twice as a static-pie, each checking how it was started;
# then tests/programs/hello.c, whose greeting through write(2) must reach the serial log before its line; then
# tests/programs/lazy_memory.c, its bss and stack mapped on first touch, its line before the kernel's, then SIGSEGV;
# then tests/programs/mmap_check.c, its mappings as Linux's, its line before the kernel's, then SIGSEGV on a page it
# unmapped; then tests/programs/brk_check.c, its heap as Linux's, its line first, then SIGSEGV on a page it gave back;
# then tests/programs/mprotect_check.c, its rights as Linux's, then SIGSEGV on a page it made read-only;
# then tests/programs/madvise_check.c, its pages dropped and mapped ahead as Linux's, its line before the kernel's;
# then tests/programs/mremap_check.c, its blocks moved as Linux's, then SIGSEGV where one was before;
# then tests/programs/mlock_check.c, its memory locked and faulted in as Linux's, its line before the kernel's;
# then tests/programs/limits_check.c, its limits as Linux's, then SIGSEGV past the stack limit it set;
# then tests/programs/rseq_check.c, preempted in its critical sections, then SIGSEGV with its area unmapped;
# then tests/programs/arch_prctl_check.c, FS and GS set by call and, as AT_HWCAP2 allows, by itself;
# then tests/programs/clock_check.c, the date and the clocks by system call;
# then tests/programs/vdso_check.c, the clocks read by the vDSO, then SIGSEGV on the clock's page;
# then tests/programs/call_cost.c, timing a system call (its numbers are for real machines).
# The CPU is tools/qemu_run.py's default with FSGSBASE, which qemu64 lacks.
# Then tests/programs/startup_check.c, the calls a libc starts with; and tests/programs/hello_libc.c linked with musl
# (external/musl-hello/) and, on a PC that keeps it, glibc (docs/architecture/external.md), no call of theirs built
# here left unanswered.
HELLO_GLIBC_FILE := $(wildcard tests/programs/hello_glibc.local.elf)
HELLO_GLIBC := $(if $(HELLO_GLIBC_FILE),hello_glibc)
# The machine powered on at a leap day's end, the battery clock up to 10 minutes on by the time it is read.
DATE_RUN := --date 2028-02-29T23:30:00 --expect "] rtc: setting system clock to 2028-02-29T23:3" \
    --expect-before "clock_check: the date, the clocks and the CPU time as Linux's" \
    "] test-elf: clock_check: the date and every clock told as Linux's"
LIBC_RUN := $(DATE_RUN) --expect "call_cost: " --expect "] test-elf: call_cost: a system call timed" --expect-before "startup_check: writev, getrandom, set_robust_list and IDs as Linux's" \
    "] test-elf: startup_check: writev, getrandom, set_robust_list and IDs answered as Linux's" \
    --expect-before "hello_musl: hello from libc, 3 arguments, the last world, pi 3.142" \
    "] test-elf: hello_musl: musl's printf, unchanged" \
    --reject "(writev) not implemented" --reject "(getrandom) not implemented" \
    --reject "(set_robust_list) not implemented" --reject "(set_tid_address) not implemented" \
    --reject "(clock_gettime) not implemented" --reject "(prlimit64) not implemented" \
    --reject "(rseq) not implemented" \
    --expect-before "rseq_check: started over when preempted, its core's number kept" \
    "] test-elf: rseq_check: SIGSEGV once preempted without its area" \
    $(if $(HELLO_GLIBC),--expect-before "hello_glibc: hello from libc$(COMMA) 3 arguments$(COMMA) the last world$(COMMA) pi 3.142" \
    "] test-elf: hello_glibc: glibc's printf$(COMMA) unchanged",--expect "] test-elf: hello_glibc skipped: not on this PC")
FSGSBASE_CPU := qemu64,+rdrand,+rdseed,+x2apic,+fsgsbase
boot-elf-test_COMMAND_LINE := test-exit test-elf
boot-elf-test_MODULES := stack_check stack_check_pie hello lazy_memory mmap_check brk_check mprotect_check \
    madvise_check mremap_check mlock_check limits_check rseq_check arch_prctl_check clock_check vdso_check call_cost startup_check hello_musl $(HELLO_GLIBC)
VDSO_CHECKED := "] test-elf: vdso_check: SIGSEGV on the clock's page$(COMMA) twice; the library never changed"
boot-elf-test_RUN := --smp 2 --cpu $(FSGSBASE_CPU) $(LIBC_RUN) \
    --expect-before "vdso_check: the core's number from the GDT" $(VDSO_CHECKED) \
    --expect-before "vdso_check: the vDSO as Linux's, the time read without a system call" $(VDSO_CHECKED) \
    --expect "] test-elf: stack_check, a static program, found its registers, stack and memory as Linux starts them" \
    --expect "] test-elf: stack_check_pie, a static-pie at 0x" --expect ", the same" \
    --expect "] test-elf: two loads of stack_check_pie: different bases, stacks and mmap bases, each below its stack" \
    --expect-before "Hello, world!" "] test-elf: hello: write's refusals as Linux's, its greeting, exit_group(0)" \
    --expect-before "lazy_memory: 4 MiB of bss and of stack, each page on first touch" \
    "] test-elf: lazy_memory: SIGSEGV past its 8 MiB stack limit" \
    --expect-before "mmap_check: mappings placed, replaced, refused and unmapped as Linux's" \
    "] test-elf: mmap_check: SIGSEGV on a page it unmapped" \
    --expect-before "brk_check: the heap grown, shrunk and refused as Linux's" \
    "] test-elf: brk_check: SIGSEGV on a heap page it gave back" \
    --expect-before "mprotect_check: rights changed, refused and given back as Linux's" \
    "] test-elf: mprotect_check: SIGSEGV on a page it made read-only" \
    --expect-before "madvise_check: pages dropped, kept and mapped ahead as Linux's" \
    "] test-elf: madvise_check: madvise answered as Linux's" \
    --expect-before "mremap_check: blocks grown, shrunk, moved and refused as Linux's" \
    "] test-elf: mremap_check: SIGSEGV where its block was before it moved" \
    --expect-before "mlock_check: memory locked, faulted in and kept as Linux's" \
    "] test-elf: mlock_check: mlock answered as Linux's" \
    --expect-before "limits_check: limits read, set and kept to as Linux's, 12 MiB of stack among them" \
    "] test-elf: limits_check: SIGSEGV past the stack limit it set" \
    --expect "VmData " --expect " exceed data ulimit 4194304. Update limits or use boot option ignore_rlimit_data." \
    --expect-before "arch_prctl_check: FS and GS as Linux's, FSGSBASE on" \
    "] test-elf: arch_prctl_check: thread-local data reached through FS and GS"
# The same with Linux's norandmaps: the stack at user space's top, mmap's base 128 MiB below it, the static-pie under
# that, at the same places each time; the heap right above the bss. And with Linux's nofsgsbase on a CPU with it, and on
# the HPET, which a program cannot read, so the vDSO makes the system call; and with RDPID. Two programs the first boot
# runs are left out by test-elf-skip= and their modules, so a real machine's skip is tested: its words add up, and one
# naming an unknown program is refused whole, call_cost in it still run.
boot-elf-norandmaps-test_COMMAND_LINE := test-exit test-elf norandmaps nofsgsbase pti=on clocksource=hpet \
    test-elf-skip=madvise_check test-elf-skip=mlock_check test-elf-skip=call_cost,nonesuch
boot-elf-norandmaps-test_MODULES := stack_check stack_check_pie hello lazy_memory mmap_check brk_check mprotect_check \
    mremap_check limits_check rseq_check arch_prctl_check clock_check vdso_check call_cost startup_check hello_musl $(HELLO_GLIBC)
boot-elf-norandmaps-test_RUN := --smp 2 --cpu $(FSGSBASE_CPU),+rdpid,+rdtscp $(LIBC_RUN) \
    --expect-in-order "] test-elf: madvise_check skipped: test-elf-skip" \
    --expect-in-order "] test-elf: mlock_check skipped: test-elf-skip" \
    --expect "Booting kernel: \`call_cost,nonesuch' invalid for parameter \`test-elf-skip'" \
    --expect-before "vdso_check: the core's number by RDPID" $(VDSO_CHECKED) \
    --expect-before "vdso_check: the vDSO as Linux's, the time by its system call" $(VDSO_CHECKED) \
    --expect "] Kernel/User page tables isolation: force enabled on command line." \
    --expect "] page-table isolation: programs run on a table of their own, " \
    --expect " pages of the kernel in it for 2 cores" \
    --expect "] test-elf: stack_check, a static program, found its registers, stack and memory as Linux starts them" \
    --expect "] test-elf: stack_check_pie, a static-pie at 0x7ffff7ff" \
    --expect "] test-elf: norandmaps: two loads of stack_check_pie at the same places, the stack's top at 0x7ffffffff000" \
    --expect-before "Hello, world!" "] test-elf: hello: write's refusals as Linux's, its greeting, exit_group(0)" \
    --expect-before "lazy_memory: 4 MiB of bss and of stack, each page on first touch" \
    "] test-elf: lazy_memory: SIGSEGV past its 8 MiB stack limit" \
    --expect-before "mmap_check: mappings placed, replaced, refused and unmapped as Linux's" \
    "] test-elf: mmap_check: SIGSEGV on a page it unmapped" \
    --expect-before "brk_check: the heap grown, shrunk and refused as Linux's" \
    "] test-elf: brk_check: SIGSEGV on a heap page it gave back" \
    --expect-before "mprotect_check: rights changed, refused and given back as Linux's" \
    "] test-elf: mprotect_check: SIGSEGV on a page it made read-only" \
    --reject "madvise_check: pages dropped" --reject "mlock_check: memory locked" \
    --expect-before "mremap_check: blocks grown, shrunk, moved and refused as Linux's" \
    "] test-elf: mremap_check: SIGSEGV where its block was before it moved" \
    --expect-before "limits_check: limits read, set and kept to as Linux's, 12 MiB of stack among them" \
    "] test-elf: limits_check: SIGSEGV past the stack limit it set" \
    --expect "VmData " --expect " exceed data ulimit 4194304. Update limits or use boot option ignore_rlimit_data." \
    --expect-before "arch_prctl_check: FS and GS as Linux's, FSGSBASE off" \
    "] test-elf: arch_prctl_check: thread-local data reached through FS and GS" \
    --expect "] FSGSBASE disabled via kernel command line"
# The preemption test with the base slice set (sched_base_slice_ns=): 2 ms on 2 cores, not the scaled 1.4 ms; a
# longer slice leaves too few turns in its 50 ms (5 ms gave 3 and 2, the first holding a lock for 3 slices).
boot-slice-test_COMMAND_LINE := test-exit test-preempt sched_base_slice_ns=2000000
boot-slice-test_RUN := --smp 2 --expect " ms of 2000 us slices"
# Sleeping and waking across 4 cores (docs/architecture/sched.md): threads on CPUs 1 and 2 ping-pong on wait queues,
# each wake crossing cores; a short-sliced thread woken from CPU 0 preempts CPU 3's spinner by the kick alone.
boot-wake-test_COMMAND_LINE := test-exit test-wake
boot-wake-test_RUN := --smp 4 --expect "] smp: Brought up 1 node, 4 CPUs" \
    --expect "] test-wake: CPU 1's wakes: " --expect "] test-wake: CPU 3's wakes: " \
    --expect "] test-wake: 10000 round trips between CPUs 1 and 2 in " --expect " ms, no wake lost" \
    --expect "] test-wake: a short-sliced thread woken from CPU 0 preempted CPU 3's spinner in " \
    --expect "] test-wake: a thread free to move, asleep on busy CPU 3, woke on CPU 1"
# Four spinning threads made on CPU 0 spread to four CPUs by the kick to an idle core alone.
boot-balance-test_COMMAND_LINE := test-exit test-balance
boot-balance-test_RUN := --smp 4 --expect "] smp: Brought up 1 node, 4 CPUs" \
    --expect "] test-balance: 4 threads made on CPU 0 ran on CPUs 0-3, spread in "
# Linux's hackbench on 4 cores (sched/stress.h): 64 threads made on CPU 0 sleep and wake each other passing 51200
# messages, each once and in order, on every CPU.
boot-wake-stress-test_COMMAND_LINE := test-exit test-wake-stress
boot-wake-stress-test_RUN := --smp 4 --expect "] smp: Brought up 1 node, 4 CPUs" \
    --expect "] test-wake-stress: CPU 3's wakes: " \
    --expect "] test-wake-stress: 64 threads made and woken on CPU 0 in " \
    --expect "] test-wake-stress: they passed 51200 messages on CPUs 0-3 in " --expect " ms, each once and in order"
# A panic in a thread: its call trace ends at the thread's first code, nothing past it.
boot-thread-panic-test_COMMAND_LINE := test-exit test-thread-panic
boot-thread-panic-test_RUN := --want panicked --expect "] Kernel panic - not syncing: test-thread-panic in test-panic" \
    --expect "]  \#0 ffffffff" --expect " panicInThread+0x" --expect "]  \#1 ffffffff" --expect " threadStart+0x" \
    --expect "]  \#2 ffffffff" --expect " archThreadStart+0x" --reject "]  \#3 "
# A thread's stack overflowing into its guard page: caught as the boot stack's is, the thread's stack watched.
boot-thread-overflow-test_COMMAND_LINE := test-exit test-thread-overflow
boot-thread-overflow-test_RUN := --want panicked \
    --expect "] BUG: TASK stack guard page was hit at ffff" --reject "hit at ffffffff" \
    --expect "] Oops: stack guard page: 0000 [\#1]" --expect "] RIP: 0010:overflowThreadStack+0x" \
    --expect "] Kernel panic - not syncing: TASK stack guard hit"
boot-stack-overflow-test_COMMAND_LINE := test-exit test-stack-overflow
boot-stack-overflow-test_RUN := --want panicked \
    --expect "] BUG: TASK stack guard page was hit at ffffffff" --expect " (stack is ffffffff" \
    --expect "] Oops: stack guard page: 0000 [\#1]" --expect "] RIP: 0010:overflowStack+0x" \
    --expect "] Kernel panic - not syncing: TASK stack guard hit"
# A write to the interrupt table, where sidt says it is, once the boot made it read-only: a page fault, the page
# present but not writable.
boot-idt-write-test_COMMAND_LINE := test-exit test-idt-write
boot-idt-write-test_RUN := --want panicked \
    --expect "] BUG: unable to handle page fault for address: ffffffff" \
    --expect "] \#PF: supervisor write access in kernel mode" \
    --expect "] \#PF: error_code(0x0003) - permissions violation" --expect "] RIP: 0010:runPanicTests+0x"
# A read of address 0: a page fault, Linux's three lines naming it a NULL pointer dereference.
boot-null-read-test_COMMAND_LINE := test-exit test-null-read
boot-null-read-test_RUN := --want panicked \
    --expect "] BUG: kernel NULL pointer dereference, address: 0000000000000000" \
    --expect "] \#PF: supervisor read access in kernel mode" \
    --expect "] \#PF: error_code(0x0000) - not-present page" --expect "] Oops: Oops: 0000 [\#1]" \
    --expect "] RIP: 0010:runPanicTests+0x" --expect "] CR2: 0000000000000000 CR3: " \
    --expect "] Kernel panic - not syncing: Fatal exception"
# Linux's lkdtm cases (test-fault=, src/init/main.c), a test each, named after the case: a write to the kernel's code
# or read-only data, a page present but not writable; a run of read-only data, the stack, kmalloc or vmalloc memory,
# a page present but not executable. A protection missing, the case logs FAIL and the boot passes.
boot-write-kern-test_COMMAND_LINE := test-exit test-fault=WRITE_KERN
boot-write-ro-test_COMMAND_LINE := test-exit test-fault=WRITE_RO
boot-write-per-core-test_COMMAND_LINE := test-exit test-fault=WRITE_PER_CORE
boot-write-direct-map-test_COMMAND_LINE := test-exit test-fault=WRITE_DIRECT_MAP
boot-exec-rodata-test_COMMAND_LINE := test-exit test-fault=EXEC_RODATA
boot-exec-stack-test_COMMAND_LINE := test-exit test-fault=EXEC_STACK
boot-exec-kmalloc-test_COMMAND_LINE := test-exit test-fault=EXEC_KMALLOC
boot-exec-vmalloc-test_COMMAND_LINE := test-exit test-fault=EXEC_VMALLOC
# $(call WRITE_FAULT_RUN,<how the address starts>)
WRITE_FAULT_RUN = --want panicked --expect "] boot: test-fault: attempting bad write at $(1)" \
    --expect "] BUG: unable to handle page fault for address: $(1)" \
    --expect "] \#PF: supervisor write access in kernel mode" \
    --expect "] \#PF: error_code(0x0003) - permissions violation" --expect "] RIP: 0010:runFaultTest+0x" \
    --expect "] Kernel panic - not syncing: Fatal exception" --reject "test-fault: FAIL"
EXEC_FAULT_RUN := --want panicked --expect "] boot: test-fault: attempting bad execution at " \
    --expect "] kernel tried to execute NX-protected page - exploit attempt? (uid: 0)" \
    --expect "] \#PF: supervisor instruction fetch in kernel mode" \
    --expect "] \#PF: error_code(0x0011) - permissions violation" \
    --expect "] Kernel panic - not syncing: Fatal exception" --reject "test-fault: FAIL"
boot-write-kern-test_RUN := $(call WRITE_FAULT_RUN,ffffffff)
boot-write-ro-test_RUN := $(call WRITE_FAULT_RUN,ffffffff)
boot-write-per-core-test_RUN := $(call WRITE_FAULT_RUN,ffffffff)
boot-write-direct-map-test_RUN := $(call WRITE_FAULT_RUN,ffff) --reject "bad write at ffffffff"
# Where a symbol names the place, RIP says the fetch failed there.
boot-exec-rodata-test_RUN := $(EXEC_FAULT_RUN) --expect "] RIP: 0010:RETURN_CODE+0x0/0x1"
boot-exec-stack-test_RUN := $(EXEC_FAULT_RUN) --expect "] RIP: 0010:bootStack+0x"
boot-exec-kmalloc-test_RUN := $(EXEC_FAULT_RUN)
# KASLR moved vmalloc, so the buffer is not at the fixed place's start: false only once in about 31,000 boots, when the
# draw lands there.
boot-exec-vmalloc-test_RUN := $(EXEC_FAULT_RUN) \
    --expect "; KASLR: it (1 TiB), vmalloc and the page array moved in 1 GiB steps through 92 TiB" \
    --reject "bad execution at ffffc0000"
# nokaslr: the regions at their fixed places, the kernel not slid (Limine's kaslr off too), seen in the vmalloc
# buffer's address.
boot-nokaslr-test_COMMAND_LINE := test-exit nokaslr test-fault=EXEC_VMALLOC
boot-nokaslr-test_RUN := $(EXEC_FAULT_RUN) \
    --expect "; KASLR: off (nokaslr), the regions at their fixed places" \
    --expect "bad execution at ffffc0000" --expect "] Kernel Offset: 0x0 from" --reject "the loader slid the kernel anyway"
# A page given back to the buddy twice: the kernel's buddy panics, naming the block.
boot-double-free-test_COMMAND_LINE := test-exit test-double-free
boot-double-free-test_RUN := --want panicked --expect "] Kernel panic - not syncing: bad free of the block at " \
    --expect ", order 0: "
# A kmalloc block freed twice: the slab panics, saying the slot is free.
boot-double-kfree-test_COMMAND_LINE := test-exit test-double-kfree
boot-double-kfree-test_RUN := --want panicked --expect "] Kernel panic - not syncing: bad kfree of " \
    --expect ": already free"
# A console that panics while the panic prints on it: the nested panic's one raw line.
boot-nested-panic-test_COMMAND_LINE := test-exit test-panic-in-panic
boot-nested-panic-test_RUN := --want panicked --expect "Kernel panic in the panic: a console panicked"
# A kmalloc block overflowing over the next free slot: the slab finds its link leads to no free slot and panics.
boot-corrupt-link-test_COMMAND_LINE := test-exit test-corrupt-link
boot-corrupt-link-test_RUN := --want panicked \
    --expect "] Kernel panic - not syncing: slab corrupt: the free slot at " --expect ", no free slot of its slab"
# A vmalloc buffer freed twice: the second finds no buffer there and the kernel panics.
boot-bad-vfree-test_COMMAND_LINE := test-exit test-bad-vfree
boot-bad-vfree-test_RUN := --want panicked --expect "] Kernel panic - not syncing: bad vfree of " \
    --expect ": not a buffer vmalloc handed out"
# The allocators' stress test on real pages: every free page taken in each order, then random kmalloc and vmalloc
# blocks, each patterned and checked; it panics on what it finds (docs/research/STRESS.md). Without init_on_alloc:
# zeroing 240 MiB twelve times took 4.3 of its 9.4 s, and the Windows tests check the zeroing.
boot-stress-test_COMMAND_LINE := test-exit test-stress init_on_alloc=0
boot-stress-test_RUN := --expect "] boot: test-stress: order 10: " --expect "] boot: test-stress: order  0: " \
    --expect " pages free before, " --expect " vmalloc blocks patterned, checked, freed" \
    --expect "] boot: test-stress: passed"
# Without tsc=reliable, QEMU's TSC, never invariant, is refused as the clock: the HPET is the clock, on two cores
# (no warp test), its 1 ms event and the idle wake on the APIC timer measured against it.
BOOT_TESTS_UNTRUSTED_TSC := boot-hpet-clock-test
boot-hpet-clock-test_COMMAND_LINE := test-exit test-idle
boot-hpet-clock-test_RUN := --smp 2 --expect "] tsc: not invariant, so not the clock (tsc=reliable trusts it)" \
    --expect "] clocksource: Switched to clocksource hpet" --reject "] tsc: Detected " \
    --expect "] APIC: timer: one-shot, divide by 1, " --expect " MHz, measured against the HPET" \
    --expect "] timer: lapic on vector 0xec; an event 1 ms ahead fired " --reject "TSC deadline timer available" \
    --reject "Refined TSC" --reject "TSC synchronization" --expect "] smp: Brought up 1 node, 2 CPUs" \
    --expect "] boot: test-idle: woken from halt by the timer after 15"
# Linux's clocksource=acpi_pm, the TSC trusted: the PM timer is the clock, its 32 bits stretched, after Linux's check.
boot-pm-clock-test_COMMAND_LINE := test-exit test-idle clocksource=acpi_pm
boot-pm-clock-test_RUN := --expect "] clocksource: Switched to clocksource acpi_pm" --reject "PM-Timer had" --reject "PM-Timer failed" \
    --expect " MHz, measured against the PM timer" --expect "] timer: lapic on vector 0xec; an event 1 ms ahead fired " \
    --expect "] boot: test-idle: woken from halt by the timer after 15" --reject "Override clocksource"
# QEMU's plain CPU, with neither RDSEED nor RDRAND: the kernel refuses a guessable seed and panics.
boot-no-random-test_COMMAND_LINE := test-exit
boot-no-random-test_RUN := --cpu qemu64 --want panicked \
    --expect "] Kernel panic - not syncing: no random source: the CPU has no working RDSEED or RDRAND"
bootTestFiles = $(BOOT_FILES:$(BOOT_FOLDER)/%=$(BUILD)/$(1)/%) $(addprefix $(BUILD)/$(1)/,$($(1)_MODULES))
ALL_BOOT_TEST_FILES := $(foreach test,$(BOOT_TESTS),$(call bootTestFiles,$(test)))
TESTS := $(BUILD)/tests.exe
COMPILE_COMMANDS := compile_commands.json

.PHONY: all kernel boot boot-tests $(BOOT_TESTS) tests test clean FORCE

all: kernel boot tests $(COMPILE_COMMANDS)

kernel: $(KERNEL)

boot: $(BOOT_FILES)

# How many boot tests run at once (the user's choice, Dec 3, 2026): 4, which leaves the machine room for other work,
# as 8 took every hardware thread (make test BOOT_TEST_JOBS=1 for one after another). Measured in
# docs/architecture/boot-tests.md.
BOOT_TEST_JOBS := 4
# The places boots claim as they end, for the window's progress line ("5/27"): tools/qemu_run.py's PLACES.
BOOT_PLACES := $(BUILD)/boot-places

# Every boot test, BOOT_TEST_JOBS at once, each one's output kept whole (-O). A failure starts no more, as before.
boot-tests: $(ALL_BOOT_TEST_FILES)
	rm -rf $(BOOT_PLACES)
	$(MAKE) --no-print-directory -j$(BOOT_TEST_JOBS) -O $(BOOT_TESTS) BOOT_TEST_LIST="--progress $(words $(BOOT_TESTS))"

# Seconds a boot test may take: only a hang should reach it, past the tests' own limit (src/init/test_wait.h), so the
# kernel says first what hung.
BOOT_TEST_TIMEOUT := 60
# A boot test's run, the same alone (make boot-test) and in the list, where BOOT_TEST_LIST adds --progress.
bootTestRun = python -I tools/qemu_run.py $(1) --boot $(BUILD)/$(1) --timeout $(BOOT_TEST_TIMEOUT) $($(1)_RUN) $(BOOT_TEST_LIST)

# Each boot test's folder and its target. The entry is limine.conf's last block, so a line added at the end belongs
# to it; the Makefile is a prerequisite, as the command line lives here, and glibc's hello world, a module once it
# is there. QEMU's software CPU never says its TSC is
# invariant, so each test trusts it with tsc=reliable, but those checking the kernel refuses it. A test with nokaslr
# gets Limine's kaslr off too, as Linux's nokaslr stops both slides. A test's _MODULES, programs from
# $(BUILD)/programs, go in its folder, each named by its module_string.
define bootTest
$(BUILD)/$(1)/EFI/BOOT/BOOTX64.EFI $(BUILD)/$(1)/whisker.elf: $(BUILD)/$(1)/%: $(BOOT_FOLDER)/%
	$$(copyFile)

$(addprefix $(BUILD)/$(1)/,$($(1)_MODULES)): $(BUILD)/$(1)/%: $(BUILD)/programs/%
	$$(copyFile)

$(BUILD)/$(1)/limine.conf: src/boot/limine.conf Makefile $(HELLO_GLIBC_FILE)
	@mkdir -p $$(dir $$@)
	{ $(if $(filter nokaslr,$($(1)_COMMAND_LINE)),sed 's/kaslr: yes/kaslr: no/' $$<,cat $$<); echo '    cmdline: $(if $(filter $(1),$(BOOT_TESTS_UNTRUSTED_TSC)),,tsc=reliable )$$($(1)_COMMAND_LINE)'; $(foreach module,$($(1)_MODULES),echo '    module_path: boot():/$(module)'; echo '    module_string: $(module)';) } > $$@

$(1): $(call bootTestFiles,$(1))
	$$(call bootTestRun,$(1))
endef
$(foreach test,$(BOOT_TESTS),$(eval $(call bootTest,$(test))))

tests: $(TESTS)

# The tools' Python tests run with the C ones, so a broken check or hook fails the suite too.
TOOL_TESTS := $(foreach file,$(call findFiles,tools,*.py),$(if $(filter test_%,$(notdir $(file))),$(file)))

# make test TEST_ARGUMENTS="--times page": arguments for tests.exe (a name filter, --times).
test: $(TESTS) $(ALL_BOOT_TEST_FILES)
	$(TESTS) $(TEST_ARGUMENTS)
	python -I tools/window.py "format and docs checks"
	python -I tools/format_check.py
	python -I tools/docs_check.py
	python -I tools/window.py "the tools' tests: $(words $(TOOL_TESTS)) scripts"
	$(foreach script,$(TOOL_TESTS),python -I $(script) &&) true
	python -I tools/window.py "boot tests: $(words $(BOOT_TESTS)), each in a hidden QEMU"
	$(MAKE) --no-print-directory boot-tests
	$(if $(HELLO_GLIBC),,@echo "hello_glibc skipped: to run it too, python -I tools/fetch_glibc.py (once$(COMMA) 5 MB)")

clean:
	rm -rf $(BUILD) $(COMPILE_COMMANDS)

# Linked twice: first without the lists of branches to the thunks and the jumps against ITS, which are made from that
# link's record, then with them. The code lies first, so they move none of it.
$(BUILD)/whisker-unlisted.elf: $(KERNEL_OBJECTS) src/arch/kernel.ld
	$(LD) $(KERNEL_LDFLAGS) --strip-debug --emit-relocs -o $@ $(KERNEL_OBJECTS)

$(THUNK_PLACES): $(BUILD)/whisker-unlisted.elf tools/thunk_places.py
	python -I tools/thunk_places.py $< $@

$(KERNEL): $(KERNEL_OBJECTS) $(THUNK_PLACES_OBJECT) src/arch/kernel.ld
	$(LD) $(KERNEL_LDFLAGS) -o $@ $(KERNEL_OBJECTS) $(THUNK_PLACES_OBJECT)

$(BOOT_FOLDER)/EFI/BOOT/BOOTX64.EFI: external/limine/BOOTX64.EFI
	$(copyFile)

$(BOOT_FOLDER)/limine.conf: src/boot/limine.conf
	$(copyFile)

$(BOOT_FOLDER)/whisker.elf: $(KERNEL)
	$(copyFile)

$(BUILD)/generated/%.c: src/%.font tools/font_build.py tools/font_lines.py tools/png.py
	python -I tools/font_build.py $< $@

$(BUILD)/generated/%.c: src/%.picture tools/picture_build.py tools/png.py
	python -I tools/picture_build.py $< $@

# The banner's values (src/init/version.c): the version and the last commit's date. Checked on every build but
# rewritten only when they change, so a new commit rebuilds one file, and an unchanged tree nothing.
COMMIT_DATE := $(or $(shell git log -1 --format=%cd --date=format:"%b %d %Y" 2>/dev/null),no commit date)
VERSION_VALUES := $(BUILD)/generated/init/version_values.h
$(VERSION_VALUES): FORCE
	@mkdir -p $(dir $@)
	@printf '#define KERNEL_VERSION "%s"\n#define KERNEL_DATE "%s"\n' "$(VERSION)" "$(COMMIT_DATE)" > $@.new
	@if [ "$$(cat $@.new)" = "$$(cat $@ 2>/dev/null)" ]; then rm $@.new; else mv $@.new $@; fi
FORCE:

$(BUILD)/kernel/src/init/version.o: KERNEL_CFLAGS += -I$(BUILD)/generated
$(BUILD)/kernel/src/init/version.o: $(VERSION_VALUES)

# The vDSO (docs/architecture/vdso.md): src/vdso/ built as a Linux shared library, then put whole into the kernel. Both
# hash tables, as Linux's: older libcs read only the first kind. No jump tables: a jump by pointer would need a defence.
# No loops unrolled: what programs run fits the first page, so one TLB entry; debuggers' section headers are past it.
VDSO := $(BUILD)/generated/proc/vdso.so
VDSO_OBJECTS := $(VDSO_SOURCES:%.c=$(BUILD)/vdso/%.o) $(VDSO_ASSEMBLY:%.S=$(BUILD)/vdso/%.o)
VDSO_CFLAGS := -target x86_64-unknown-linux-gnu -std=c23 $(WARNINGS) -O2 -ffreestanding -nostdlibinc \
    -fno-stack-protector -fPIC -fno-jump-tables -fno-unroll-loops -fasynchronous-unwind-tables -Isrc -MMD -MP
VDSO_LDFLAGS := -m elf_x86_64 -shared -soname linux-vdso.so.1 --hash-style=both --build-id=sha1 --eh-frame-hdr \
    --no-undefined -Bsymbolic -z text -z noexecstack --strip-all

$(BUILD)/vdso/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(VDSO_CFLAGS) -c $< -o $@

$(BUILD)/vdso/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(VDSO_CFLAGS) -c $< -o $@

$(VDSO): $(VDSO_OBJECTS) src/vdso/vdso.ld
	@mkdir -p $(dir $@)
	$(LD) $(VDSO_LDFLAGS) -T src/vdso/vdso.ld -o $@ $(VDSO_OBJECTS)

$(BUILD)/kernel/src/proc/vdso_image.o: KERNEL_CFLAGS += -I$(dir $(VDSO))
$(BUILD)/kernel/src/proc/vdso_image.o: $(VDSO)

$(BUILD)/kernel/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(KERNEL_CFLAGS) -MJ $@.json -c $< -o $@

$(BUILD)/kernel/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(KERNEL_CFLAGS) -MJ $@.json -c $< -o $@

$(TESTS): $(TEST_OBJECTS)
	$(CC) $(TEST_LDFLAGS) -o $@ $(TEST_OBJECTS)

# Linux programs for the boot tests (tests/programs/), built by Clang for x86-64 Linux without a libc, each twice: a
# static program at lld's fixed addresses, and a static-pie (<name>_pie) the kernel places itself. Both start at
# tests/programs/start.S. Limine hands them to the kernel as modules (a boot test's _MODULES).
PROGRAM_CFLAGS := -target x86_64-unknown-linux-gnu -std=c23 $(WARNINGS) -O2 -ffreestanding -nostdlib -nostdlibinc \
    -fno-stack-protector -fno-asynchronous-unwind-tables -MMD -MP
PROGRAM_LDFLAGS := -m elf_x86_64 -e _start --build-id=none -z noexecstack

$(BUILD)/programs/static/%.o: tests/programs/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PROGRAM_CFLAGS) -fno-pic -c $< -o $@

$(BUILD)/programs/static/%.o: tests/programs/%.S
	@mkdir -p $(dir $@)
	$(CC) $(PROGRAM_CFLAGS) -fno-pic -c $< -o $@

$(BUILD)/programs/pie/%.o: tests/programs/%.c
	@mkdir -p $(dir $@)
	$(CC) $(PROGRAM_CFLAGS) -fPIE -c $< -o $@

$(BUILD)/programs/pie/%.o: tests/programs/%.S
	@mkdir -p $(dir $@)
	$(CC) $(PROGRAM_CFLAGS) -fPIE -c $< -o $@

# The shorter stem wins, so <name>_pie takes the second rule.
$(BUILD)/programs/%: $(BUILD)/programs/static/%.o $(BUILD)/programs/static/start.o
	$(LD) -static $(PROGRAM_LDFLAGS) -o $@ $^

$(BUILD)/programs/%_pie: $(BUILD)/programs/pie/%.o $(BUILD)/programs/pie/start.o
	$(LD) -pie --no-dynamic-linker -z text $(PROGRAM_LDFLAGS) -o $@ $^

# The hello worlds linked with others' libcs, as they are.
$(BUILD)/programs/hello_musl: external/musl-hello/hello_musl
	$(copyFile)

$(BUILD)/programs/hello_glibc: tests/programs/hello_glibc.local.elf
	$(copyFile)

# The kernel's memset, memcpy, memmove and memcmp under other names in the tests: Windows' own serve the test program,
# so a bug in ours fails its test instead of breaking the framework (src/lib/memory.h).
MEMORY_RENAMES := -Dmemset=kernelMemset -Dmemcpy=kernelMemcpy -Dmemmove=kernelMemmove -Dmemcmp=kernelMemcmp
$(BUILD)/tests/src/lib/memory.o $(BUILD)/tests/tests/memory_test.o: TEST_CFLAGS += $(MEMORY_RENAMES)

$(BUILD)/tests/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(TEST_CFLAGS) -MJ $@.json -c $< -o $@

$(BUILD)/tests/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(TEST_CFLAGS) -MJ $@.json -c $< -o $@

# For editors: Clang's -MJ writes one JSON entry per object, each ending in a comma; joined into an array, with the
# last comma dropped. Built from the current objects only, so a deleted source file leaves no stale entry.
$(COMPILE_COMMANDS): $(KERNEL_OBJECTS) $(TEST_OBJECTS)
	sed -e '1i [' -e '$$s/,$$/\n]/' $(addsuffix .json,$^) > $@

-include $(VDSO_OBJECTS:.o=.d) $(KERNEL_OBJECTS:.o=.d) $(TEST_OBJECTS:.o=.d) $(wildcard $(BUILD)/programs/*/*.d)
