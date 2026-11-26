# Two kinds of output, two rules: the freestanding kernel (an ELF file) and the Windows test program.
# Why each flag is here: docs/architecture/build.md.

CC := clang
LD := ld.lld
BUILD := build

# Every file matching $(2) under folder $(1), at any depth.
findFiles = $(foreach entry,$(wildcard $(1)/*),$(call findFiles,$(entry),$(2)) $(filter $(subst *,%,$(2)),$(entry)))

# A recipe copying the first prerequisite to the target, its folder made first.
copyFile = @mkdir -p $(dir $@) && cp $< $@

WARNINGS := -Wall -Wextra -Werror

# Where the kernel is linked, the top 2 GB (-mcmodel=kernel); its one home, given to the linker script and to the code
# that checks Limine put it there (both builds, so the tests check it too).
KERNEL_VIRTUAL_BASE := 0xffffffff80000000

KERNEL_CFLAGS := -target x86_64-unknown-none-elf -std=c23 $(WARNINGS) -O2 -g \
    -ffreestanding -nostdlibinc -fno-stack-protector -fno-stack-check -fno-PIC -fno-builtin \
    -ffunction-sections -fdata-sections \
    -mno-red-zone -mcmodel=kernel -mno-80387 -mno-mmx -mno-sse -mno-sse2 \
    -Isrc -isystem external/limine-protocol/include -DKERNEL_VIRTUAL_BASE=$(KERNEL_VIRTUAL_BASE) -MMD -MP
KERNEL_LDFLAGS := -m elf_x86_64 -nostdlib -static -z max-page-size=0x1000 --gc-sections \
    --defsym=KERNEL_VIRTUAL_BASE=$(KERNEL_VIRTUAL_BASE) -T src/arch/kernel.ld

# tests/fake first: its arch/io.h stands in for the kernel's, as Windows programs cannot touch I/O ports.
TEST_CFLAGS := -std=c23 $(WARNINGS) -O2 -g -Itests/fake -Isrc -isystem external/limine-protocol/include \
    -DKERNEL_VIRTUAL_BASE=$(KERNEL_VIRTUAL_BASE) -MMD -MP
TEST_LDFLAGS := -fuse-ld=lld

KERNEL_SOURCES := $(call findFiles,src,*.c)
KERNEL_OBJECTS := $(KERNEL_SOURCES:%.c=$(BUILD)/kernel/%.o)
# The tests build the kernel's lib/, boot/ and log/ too: they need no hardware, or reach it through the fake ports
# (tests/fake), so their functions are tested on Windows. Not boot/limine.c: it holds the requests a real Limine answers.
TEST_SOURCES := $(call findFiles,tests,*.c) $(call findFiles,src/lib,*.c) $(call findFiles,src/log,*.c) \
    $(filter-out src/boot/limine.c,$(call findFiles,src/boot,*.c))
TEST_OBJECTS := $(TEST_SOURCES:%.c=$(BUILD)/tests/%.o)

KERNEL := $(BUILD)/whisker.elf
# The boot folder: what a UEFI disk holds, Limine at the path firmware looks for (docs/architecture/external.md).
BOOT_FOLDER := $(BUILD)/boot
BOOT_FILES := $(BOOT_FOLDER)/EFI/BOOT/BOOTX64.EFI $(BOOT_FOLDER)/limine.conf $(BOOT_FOLDER)/whisker.elf
# The boot test's folder: the same, with the test-exit switch on the kernel's command line (docs/architecture/boot.md).
BOOT_TEST_FOLDER := $(BUILD)/boot-test
BOOT_TEST_FILES := $(BOOT_FILES:$(BOOT_FOLDER)/%=$(BOOT_TEST_FOLDER)/%)
TESTS := $(BUILD)/tests.exe
COMPILE_COMMANDS := compile_commands.json

.PHONY: all kernel boot boot-test tests test clean

all: kernel boot tests $(COMPILE_COMMANDS)

kernel: $(KERNEL)

boot: $(BOOT_FILES)

# Boots the kernel in a hidden QEMU, which passes when the kernel writes its pass code and these lines are in its serial
# log, so the log's prefix and its console are checked on QEMU's own serial port (seconds).
BOOT_TEST_EXPECT := --expect "[    0.000000] boot: serial console on COM1 at 115200 baud" \
    --expect "] boot: memory map: "
boot-test: $(BOOT_TEST_FILES)
	python -I tools/qemu_run.py boot-test --boot $(BOOT_TEST_FOLDER) $(BOOT_TEST_EXPECT)

tests: $(TESTS)

# The tools' Python tests run with the C ones, so a broken check or hook fails the suite too.
TOOL_TESTS := $(foreach file,$(call findFiles,tools,*.py),$(if $(filter test_%,$(notdir $(file))),$(file)))

# make test TEST_ARGUMENTS="--times page": arguments for tests.exe (a name filter, --times).
test: $(TESTS) $(BOOT_TEST_FILES)
	$(TESTS) $(TEST_ARGUMENTS)
	python -I tools/format_check.py
	python -I tools/docs_check.py
	$(foreach script,$(TOOL_TESTS),python -I $(script) &&) true
	$(MAKE) --no-print-directory boot-test

clean:
	rm -rf $(BUILD) $(COMPILE_COMMANDS)

$(KERNEL): $(KERNEL_OBJECTS) src/arch/kernel.ld
	$(LD) $(KERNEL_LDFLAGS) -o $@ $(KERNEL_OBJECTS)

$(BOOT_FOLDER)/EFI/BOOT/BOOTX64.EFI: external/limine/BOOTX64.EFI
	$(copyFile)

$(BOOT_FOLDER)/limine.conf: src/boot/limine.conf
	$(copyFile)

$(BOOT_FOLDER)/whisker.elf: $(KERNEL)
	$(copyFile)

$(BOOT_TEST_FOLDER)/EFI/BOOT/BOOTX64.EFI $(BOOT_TEST_FOLDER)/whisker.elf: $(BOOT_TEST_FOLDER)/%: $(BOOT_FOLDER)/%
	$(copyFile)

# The entry is the file's last block, so a line added at the end belongs to it.
$(BOOT_TEST_FOLDER)/limine.conf: src/boot/limine.conf
	@mkdir -p $(dir $@)
	{ cat $<; echo '    cmdline: test-exit'; } > $@

$(BUILD)/kernel/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(KERNEL_CFLAGS) -MJ $@.json -c $< -o $@

$(TESTS): $(TEST_OBJECTS)
	$(CC) $(TEST_LDFLAGS) -o $@ $(TEST_OBJECTS)

$(BUILD)/tests/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(TEST_CFLAGS) -MJ $@.json -c $< -o $@

# For editors: Clang's -MJ writes one JSON entry per object, each ending in a comma; joined into an array, with the
# last comma dropped. Built from the current objects only, so a deleted source file leaves no stale entry.
$(COMPILE_COMMANDS): $(KERNEL_OBJECTS) $(TEST_OBJECTS)
	sed -e '1i [' -e '$$s/,$$/\n]/' $(addsuffix .json,$^) > $@

-include $(KERNEL_OBJECTS:.o=.d) $(TEST_OBJECTS:.o=.d)
