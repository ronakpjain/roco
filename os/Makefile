# roco_os build: kernel, bundled user programs, filesystem images, and tests.
# The target toolchain is roco_cc/roco_as/roco_ld from ../cc; Python 3 runs
# the image packer and test driver. See README.md for the boot story.
roco_dir ?= ../cc
SOC_DIR ?= ../soc
roco_cc ?= $(roco_dir)/build/roco_cc
roco_as ?= $(roco_dir)/build/roco_as
roco_ld ?= $(roco_dir)/build/roco_ld
PYTHON ?= python3
DOXYGEN ?= doxygen

BUILD := build
# roco_cc tops out at -O2 (there is no -O3). The kernel and filesystem
# startup path is heavier than the user runtime, and -O2 shrinks the image
# as well as the instruction count. Override for debugging if needed.
KERNEL_CFLAGS ?= -O2
USER_RUNTIME := $(addprefix $(BUILD)/,user-start.o user-syscall.o user-lib.o user_layout.o)
SHELL_OBJS := $(addprefix $(BUILD)/,user-shell.o user-shell_fs.o user-shell_jobs.o user-editor.o)
KERNEL_OBJS := $(addprefix $(BUILD)/,boot.o supervisor.o kernel.o fs.o)
BOOT_SIM := $(SOC_DIR)/build/vl_tb_soc_boot/Vtb_soc_boot

# Every image mounts a filesystem built from its own manifest. User
# programs are files under /bin, loaded by the kernel at boot and by
# spawn/exec at runtime; nothing is baked into the kernel image.
ROOTFS_TXT := $(addprefix rootfs/,base.manifest motd.txt readme.txt notes.txt hello.script)
ROOTFS_DEFAULT := $(addprefix $(BUILD)/,user-hello.elf user-worker.elf)
ROOTFS_PROBE := $(addprefix $(BUILD)/,user-hello.elf user-probe.elf)
ROOTFS_CONSOLE := $(addprefix $(BUILD)/,user-shell.elf user-worker.elf user-countdown.elf user-primes.elf user-chain.elf user-spin.elf user-alloc.elf)
ROOTFS_ELFS := $(sort $(ROOTFS_DEFAULT) $(ROOTFS_PROBE) $(ROOTFS_CONSOLE))

# Crash backtraces resolve addresses with symbol tables generated from
# linker maps: link once for the map, emit the table, link again with it.
KSYM_PROGS := hello worker shell countdown primes chain spin alloc probe
# Every user link also writes user-<name>.map, so the program ELFs are the
# prerequisites that guarantee the maps exist.
KSYM_ELFS := $(addprefix $(BUILD)/user-,$(addsuffix .elf,$(KSYM_PROGS)))
KSYM_ARGS := $(foreach p,$(KSYM_PROGS),--program /bin/$(p)=$(BUILD)/user-$(p).map)

.PHONY: all clean test console docs
# Intermediate objects and generated maps are kept so incremental rebuilds
# can reuse them; `clean` removes the whole build/ directory.
.SECONDARY: $(USER_RUNTIME) $(SHELL_OBJS) $(BUILD)/ksyms.o $(BUILD)/ksyms-stub.o $(BUILD)/ksym-kernel.elf $(BUILD)/ksym-kernel.map $(BUILD)/user-hello.o $(BUILD)/user-worker.o $(BUILD)/user-countdown.o $(BUILD)/user-primes.o $(BUILD)/user-chain.o $(BUILD)/user-spin.o $(BUILD)/user-alloc.o
all: $(BUILD)/roco_os.elf $(BUILD)/roco_os.packet.hex

# Render the C API and README without building any target objects.
docs: | $(BUILD)
	$(DOXYGEN) Doxyfile

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: %.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/kernel.o: kernel.c user/syscall.h kernel_fs.h $(roco_cc) | $(BUILD)
	$(roco_cc) $(KERNEL_CFLAGS) -c -o $@ ./$<

$(BUILD)/fs.o: fs.c kernel_fs.h $(roco_cc) | $(BUILD)
	$(roco_cc) $(KERNEL_CFLAGS) -c -o $@ ./$<

$(BUILD)/rootfs-%.S: tools/mkfs.py rootfs/%.manifest $(ROOTFS_TXT) $(ROOTFS_ELFS)
	$(PYTHON) tools/mkfs.py rootfs/$*.manifest -o $@ -I $(BUILD)

$(BUILD)/rootfs-%.o: $(BUILD)/rootfs-%.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/user-%.o: user/%.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/user-%.o: user/%.c user/syscall.h $(roco_cc) | $(BUILD)
	$(roco_cc) -c -o $@ $<

$(BUILD)/user-%.elf: $(USER_RUNTIME) $(BUILD)/user-%.o $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-$*.map -o $@ $(filter %.o,$^)

$(BUILD)/user-lib.o $(SHELL_OBJS): $(BUILD)/user-%.o: user/%.c user/lib.h user/syscall.h $(roco_cc) | $(BUILD)
	$(roco_cc) -O1 -c -o $@ $<

$(BUILD)/user-shell.o $(BUILD)/user-editor.o: user/editor.h
$(BUILD)/user-shell.o $(BUILD)/user-shell_fs.o $(BUILD)/user-shell_jobs.o: user/shell_commands.h

$(BUILD)/user-shell.elf: $(USER_RUNTIME) $(SHELL_OBJS) $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-shell.map -o $@ $(filter %.o,$^)

# First-pass link only for the map. Appending the generated table leaves
# every kernel symbol where this link put it (the table is .rodata last).
$(BUILD)/ksyms-stub.S: tools/mksyms.py | $(BUILD)
	$(PYTHON) tools/mksyms.py --stub -o $@

$(BUILD)/ksyms-stub.o: $(BUILD)/ksyms-stub.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/ksym-kernel.map: $(KERNEL_OBJS) $(BUILD)/rootfs-default.o $(BUILD)/ksyms-stub.o $(roco_ld)
	$(roco_ld) -o $(BUILD)/ksym-kernel.elf -Map $@ $(filter %.o,$^)

$(BUILD)/ksyms.S: tools/mksyms.py $(BUILD)/ksym-kernel.map $(KSYM_ELFS) | $(BUILD)
	$(PYTHON) tools/mksyms.py -o $@ --kernel $(BUILD)/ksym-kernel.map $(KSYM_ARGS)

$(BUILD)/ksyms.o: $(BUILD)/ksyms.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/roco_os.bin: $(KERNEL_OBJS) $(BUILD)/rootfs-default.o $(BUILD)/ksyms.o $(ROOTFS_DEFAULT) $(roco_ld)
	$(roco_ld) -o $(BUILD)/roco_os.elf --binary $@ $(filter %.o,$^)

$(BUILD)/roco_os.elf: $(BUILD)/roco_os.bin
	@test -f $@ || $(roco_ld) -o $@ $(KERNEL_OBJS) $(BUILD)/rootfs-default.o $(BUILD)/ksyms.o

$(BUILD)/%.packet.hex: $(BUILD)/%.bin $(SOC_DIR)/scripts/boot.py
	$(PYTHON) $(SOC_DIR)/scripts/boot.py --bin $< --emit-hex $@

$(BUILD)/user-probe.o: tests/user_probe.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/user-probe.elf: $(USER_RUNTIME) $(BUILD)/user-probe.o $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-probe.map -o $@ $(filter %.o,$^)

$(BUILD)/roco_os-probe.bin: $(KERNEL_OBJS) $(BUILD)/rootfs-probe.o $(BUILD)/ksyms.o $(ROOTFS_PROBE) $(roco_ld)
	$(roco_ld) -o $(BUILD)/roco_os-probe.elf --binary $@ $(filter %.o,$^)

$(BUILD)/roco_os-console.bin: $(KERNEL_OBJS) $(BUILD)/rootfs-console.o $(BUILD)/ksyms.o $(ROOTFS_CONSOLE) $(roco_ld)
	$(roco_ld) -o $(BUILD)/roco_os-console.elf --binary $@ $(filter %.o,$^)

# Boot the console image interactively over the simulated UART. The
# testbench passes host stdin to the shell and prints its stdout.
console: $(BUILD)/roco_os-console.packet.hex
	$(MAKE) -C $(SOC_DIR) build/vl_tb_soc_boot/Vtb_soc_boot
	$(BOOT_SIM) +packet=$< +console

# Build all three images, then run the default, probe, and console boot
# checks in tools/test_boot.py.
test: $(BUILD)/roco_os.packet.hex $(BUILD)/roco_os-probe.packet.hex $(BUILD)/roco_os-console.packet.hex
	$(MAKE) -C $(SOC_DIR) build/vl_tb_soc_boot/Vtb_soc_boot
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os.packet.hex
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os-probe.packet.hex --probe
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os-console.packet.hex --console

clean:
	rm -rf $(BUILD)
