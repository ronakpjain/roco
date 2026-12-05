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
USER_RUNTIME_LARGE := $(filter-out $(BUILD)/user_layout.o,$(USER_RUNTIME)) $(BUILD)/user_large_layout.o
USER_RUNTIME_BUILDER := $(filter-out $(BUILD)/user_layout.o,$(USER_RUNTIME)) $(BUILD)/user_builder_layout.o
SHELL_OBJS := $(addprefix $(BUILD)/,user-shell.o user-shell_fs.o user-shell_jobs.o user-editor.o)
VI_OBJS := $(addprefix $(BUILD)/,user-vi.o user-vi_buffer.o user-vi_screen.o)
CC_OBJS := $(addprefix $(BUILD)/,user-cc.o user-native_cc.o user-native_emit.o)
CC_SOURCES := $(addprefix user/,cc.c native_cc.c native_cc.h native_emit.c native_emit.h lib.c lib.h syscall.h)
KERNEL_OBJS := $(addprefix $(BUILD)/,boot.o supervisor.o kernel.o fs.o kernel_install.o kernel_flash.o install_trampoline.o)
BOOT_SIM := $(SOC_DIR)/build/vl_tb_soc_boot/Vtb_soc_boot
SOC_MODEL := $(SOC_DIR)/model/roco-model

# Every image mounts a filesystem built from its own manifest. User
# programs are files under /bin, loaded by the kernel at boot and by
# spawn/exec at runtime; nothing is baked into the kernel image.
ROOTFS_TXT := $(addprefix rootfs/,base.manifest motd.txt readme.txt notes.txt hello.script)
ROOTFS_DEFAULT := $(addprefix $(BUILD)/,user-hello.elf user-worker.elf)
ROOTFS_PROBE := $(addprefix $(BUILD)/,user-hello.elf user-probe.elf)
ROOTFS_CONSOLE := $(addprefix $(BUILD)/,user-shell.elf user-worker.elf user-countdown.elf user-primes.elf user-chain.elf user-spin.elf user-alloc.elf user-vi.elf user-cc.elf)
ROOTFS_BUILD := $(addprefix $(BUILD)/,user-shell.elf user-worker.elf user-countdown.elf user-ldkernel.elf kernel.rlk)
ROOTFS_SELFHOST := $(addprefix $(BUILD)/,user-shell.elf user-worker.elf user-countdown.elf user-cc.elf user-hash.elf cc.i)
ROOTFS_KERNEL_TARGET := $(addprefix $(BUILD)/,user-shell.elf user-worker.elf user-countdown.elf)
ROOTFS_KERNEL_BUILD := $(ROOTFS_KERNEL_TARGET) $(addprefix $(BUILD)/,user-cc.elf user-mkboot.elf kernel.i kernel-platform.bin kernel-platform.sym)
KERNEL_RELINK_OBJS := $(KERNEL_OBJS) $(BUILD)/rootfs-default.o $(BUILD)/ksyms-stub.o
KERNEL_PLATFORM_OBJS := $(addprefix $(BUILD)/,boot.o supervisor.o kernel_entries.o install_trampoline.o rootfs-kernel-target.o ksyms-stub.o)
KERNEL_SOURCES := kernel.c fs.c kernel_install.c kernel_flash.c kernel_fs.h kernel_install.h kernel_flash.h user/syscall.h

# Crash backtraces resolve addresses with symbol tables generated from
# linker maps: link once for the map, emit the table, link again with it.
KSYM_PROGS := hello worker shell countdown primes chain spin alloc probe vi cc
# Every user link also writes user-<name>.map, so the program ELFs are the
# prerequisites that guarantee the maps exist.
KSYM_ELFS := $(addprefix $(BUILD)/user-,$(addsuffix .elf,$(KSYM_PROGS)))
KSYM_ARGS := $(foreach p,$(KSYM_PROGS),--program /bin/$(p)=$(BUILD)/user-$(p).map)

.PHONY: all clean test test-model test-relink test-selfhost test-selfhost-model test-kernel-model test-kernel-flash-model test-kernel-flash-rtl console build-console selfhost-console kernel-console boot-sim flash-sim soc-model docs
# Intermediate objects and generated maps are kept so incremental rebuilds
# can reuse them; `clean` removes the whole build/ directory.
.SECONDARY: $(USER_RUNTIME) $(USER_RUNTIME_LARGE) $(USER_RUNTIME_BUILDER) $(SHELL_OBJS) $(VI_OBJS) $(CC_OBJS) $(BUILD)/ksyms.o $(BUILD)/ksyms-stub.o $(BUILD)/ksym-kernel.elf $(BUILD)/ksym-kernel.map $(BUILD)/user-hello.o $(BUILD)/user-worker.o $(BUILD)/user-countdown.o $(BUILD)/user-primes.o $(BUILD)/user-chain.o $(BUILD)/user-spin.o $(BUILD)/user-alloc.o
all: $(BUILD)/roco_os.elf $(BUILD)/roco_os.packet.hex

# Render the C API and README without building any target objects.
docs: | $(BUILD)
	$(DOXYGEN) Doxyfile

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: %.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/kernel.o: kernel.c user/syscall.h kernel_fs.h kernel_install.h $(roco_cc) | $(BUILD)
	$(roco_cc) $(KERNEL_CFLAGS) -c -o $@ ./$<

$(BUILD)/fs.o: fs.c kernel_fs.h $(roco_cc) | $(BUILD)
	$(roco_cc) $(KERNEL_CFLAGS) -c -o $@ ./$<

$(BUILD)/kernel_install.o: kernel_install.c kernel_install.h kernel_flash.h kernel_fs.h $(roco_cc) | $(BUILD)
	$(roco_cc) $(KERNEL_CFLAGS) -c -o $@ ./$<

$(BUILD)/kernel_flash.o: kernel_flash.c kernel_flash.h $(roco_cc) | $(BUILD)
	$(roco_cc) $(KERNEL_CFLAGS) -c -o $@ ./$<

$(BUILD)/rootfs-default.S: $(ROOTFS_DEFAULT)
$(BUILD)/rootfs-probe.S: $(ROOTFS_PROBE)
$(BUILD)/rootfs-console.S: $(ROOTFS_CONSOLE)
$(BUILD)/rootfs-build.S: $(ROOTFS_BUILD)
$(BUILD)/rootfs-selfhost.S: $(ROOTFS_SELFHOST)
$(BUILD)/rootfs-kernel-target.S: $(ROOTFS_KERNEL_TARGET)
$(BUILD)/rootfs-kernel-build.S: $(ROOTFS_KERNEL_BUILD)
$(BUILD)/rootfs-%.S: tools/mkfs.py rootfs/%.manifest $(ROOTFS_TXT)
	$(PYTHON) tools/mkfs.py rootfs/$*.manifest -o $@ -I $(BUILD)

$(BUILD)/rootfs-%.o: $(BUILD)/rootfs-%.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/user-%.o: user/%.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/user-%.o: user/%.c user/syscall.h $(roco_cc) | $(BUILD)
	$(roco_cc) -c -o $@ $<

$(BUILD)/user-%.elf: $(USER_RUNTIME) $(BUILD)/user-%.o $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-$*.map -o $@ $(filter %.o,$^)

$(BUILD)/user-lib.o $(BUILD)/user-ldkernel.o $(SHELL_OBJS) $(VI_OBJS) $(CC_OBJS): $(BUILD)/user-%.o: user/%.c user/lib.h user/syscall.h $(roco_cc) | $(BUILD)
	$(roco_cc) -O1 -c -o $@ $<

$(BUILD)/user-shell.o $(BUILD)/user-editor.o: user/editor.h
$(BUILD)/user-shell.o $(BUILD)/user-shell_fs.o $(BUILD)/user-shell_jobs.o: user/shell_commands.h
$(BUILD)/user-vi.o $(BUILD)/user-vi_buffer.o: user/vi_buffer.h
$(BUILD)/user-vi.o $(BUILD)/user-vi_screen.o: user/vi_screen.h
$(CC_OBJS): user/native_cc.h user/native_emit.h

$(BUILD)/user-shell.elf: $(USER_RUNTIME) $(SHELL_OBJS) $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-shell.map -o $@ $(filter %.o,$^)

$(BUILD)/user-vi.elf: $(USER_RUNTIME_LARGE) $(VI_OBJS) $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-vi.map -o $@ $(filter %.o,$^)

$(BUILD)/user-cc.elf: $(USER_RUNTIME_BUILDER) $(CC_OBJS) $(roco_ld)
	$(roco_ld) --base 0x00400000 -Map $(BUILD)/user-cc.map -o $@ $(filter %.o,$^)

$(BUILD)/cc.i: tools/mkbootstrap.py $(CC_SOURCES) $(roco_cc) | $(BUILD)
	$(PYTHON) tools/mkbootstrap.py --cc $(roco_cc) -o $@

$(BUILD)/kernel.i: tools/mkkernel.py tools/mkbootstrap.py $(KERNEL_SOURCES) $(roco_cc) | $(BUILD)
	$(PYTHON) tools/mkkernel.py source --cc $(roco_cc) $@

$(BUILD)/kernel-platform.raw: $(KERNEL_PLATFORM_OBJS) $(roco_ld)
	$(roco_ld) -o $(BUILD)/kernel-platform.elf -Map $(BUILD)/kernel-platform.map --binary $@ $(filter %.o,$^)

$(BUILD)/kernel-platform.bin: tools/mkkernel.py $(BUILD)/kernel-platform.raw
	$(PYTHON) tools/mkkernel.py platform $(BUILD)/kernel-platform.raw $(BUILD)/kernel-platform.map $@ $(BUILD)/kernel-platform.sym

$(BUILD)/kernel-platform.sym: $(BUILD)/kernel-platform.bin
	@test -f $@ || $(PYTHON) tools/mkkernel.py platform $(BUILD)/kernel-platform.raw $(BUILD)/kernel-platform.map $< $@

$(BUILD)/user-mkboot.o: user/lib.h kernel_install.h

# First-pass link only for the map. Appending the generated table leaves
# every kernel symbol where this link put it (the table is .rodata last).
$(BUILD)/ksyms-stub.S: tools/mksyms.py | $(BUILD)
	$(PYTHON) tools/mksyms.py --stub -o $@

$(BUILD)/ksyms-stub.o: $(BUILD)/ksyms-stub.S $(roco_as) | $(BUILD)
	$(roco_as) -o $@ $<

$(BUILD)/ksym-kernel.map: $(KERNEL_RELINK_OBJS) $(roco_ld)
	$(roco_ld) -o $(BUILD)/ksym-kernel.elf -Map $@ $(filter %.o,$^)

$(BUILD)/kernel.rlk: tools/mklink.py $(KERNEL_RELINK_OBJS)
	$(PYTHON) tools/mklink.py -o $@ $(filter %.o,$^)

$(BUILD)/host-relink.bin: $(KERNEL_RELINK_OBJS) $(roco_ld)
	$(roco_ld) -o $(BUILD)/host-relink.elf --binary $@ $(filter %.o,$^)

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

$(BUILD)/roco_os-build.bin: $(KERNEL_OBJS) $(BUILD)/rootfs-build.o $(BUILD)/ksyms-stub.o $(roco_ld)
	$(roco_ld) -o $(BUILD)/roco_os-build.elf --binary $@ $(filter %.o,$^)

$(BUILD)/roco_os-selfhost.bin: $(KERNEL_OBJS) $(BUILD)/rootfs-selfhost.o $(BUILD)/ksyms-stub.o $(roco_ld)
	$(roco_ld) -o $(BUILD)/roco_os-selfhost.elf --binary $@ $(filter %.o,$^)

$(BUILD)/roco_os-kernel-build.bin: $(KERNEL_OBJS) $(BUILD)/rootfs-kernel-build.o $(BUILD)/ksyms-stub.o $(roco_ld)
	$(roco_ld) -o $(BUILD)/roco_os-kernel-build.elf --binary $@ $(filter %.o,$^)

# Boot the requested console image interactively over the simulated UART. The
# testbench passes host stdin to the shell and prints its stdout.
console: $(BUILD)/roco_os-console.packet.hex
build-console: $(BUILD)/roco_os-build.packet.hex
selfhost-console: $(BUILD)/roco_os-selfhost.packet.hex
kernel-console: $(BUILD)/roco_os-kernel-build.bin | soc-model
	$(PYTHON) tools/console.py $(SOC_MODEL) --bin $<
console build-console selfhost-console: | boot-sim
	$(PYTHON) tools/console.py $(BOOT_SIM) +packet=$< +console

boot-sim:
	$(MAKE) -C $(SOC_DIR) build/vl_tb_soc_boot/Vtb_soc_boot

soc-model:
	$(MAKE) -C $(SOC_DIR)/model

# Build all three images, then run the default, probe, and console boot
# checks in tools/test_boot.py.
test: $(BUILD)/roco_os.packet.hex $(BUILD)/roco_os-probe.packet.hex $(BUILD)/roco_os-console.packet.hex | boot-sim
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os.packet.hex
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os-probe.packet.hex --probe
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os-console.packet.hex --console
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/roco_os-console.packet.hex --workbench

test-model: $(BUILD)/roco_os.bin $(BUILD)/roco_os-probe.bin $(BUILD)/roco_os-console.bin | soc-model
	$(PYTHON) tools/test_boot.py $(SOC_MODEL) $(BUILD)/roco_os.bin --model
	$(PYTHON) tools/test_boot.py $(SOC_MODEL) $(BUILD)/roco_os-probe.bin --model --probe
	$(PYTHON) tools/test_boot.py $(SOC_MODEL) $(BUILD)/roco_os-console.bin --model --console
	$(PYTHON) tools/test_boot.py $(SOC_MODEL) $(BUILD)/roco_os-console.bin --model --workbench

test-relink: $(BUILD)/roco_os-build.packet.hex $(BUILD)/host-relink.bin | boot-sim
	$(PYTHON) tools/test_relink.py $(BOOT_SIM) $< $(BUILD)/host-relink.bin $(BUILD)/guest-roco_os.bin
	$(PYTHON) $(SOC_DIR)/scripts/boot.py --bin $(BUILD)/guest-roco_os.bin --emit-hex $(BUILD)/guest-roco_os.packet.hex
	$(PYTHON) tools/test_boot.py $(BOOT_SIM) $(BUILD)/guest-roco_os.packet.hex

test-selfhost: $(BUILD)/roco_os-selfhost.packet.hex | boot-sim
	$(PYTHON) tools/test_selfhost.py $(BOOT_SIM) $< --compare-compilers

test-selfhost-model: $(BUILD)/roco_os-selfhost.bin | soc-model
	$(PYTHON) tools/test_selfhost.py $(SOC_MODEL) $< --model --compare-compilers

test-kernel-model: $(BUILD)/roco_os-kernel-build.bin | soc-model
	$(PYTHON) tools/test_kernel_build.py $(SOC_MODEL) $<

test-kernel-flash-model: $(BUILD)/roco_os-kernel-build.bin | soc-model
	$(PYTHON) tools/test_kernel_build.py $(SOC_MODEL) $< --persistent

# Cold-boot the guest-built packet through the RTL SPI reader and boot loader.
test-kernel-flash-rtl: $(BUILD)/roco_os-kernel-build.bin | soc-model flash-sim
	$(PYTHON) tools/test_kernel_flash_rtl.py $(SOC_MODEL) $(SOC_DIR)/build/vl_tb_soc_flash/Vtb_soc_boot $<

flash-sim:
	$(MAKE) -C $(SOC_DIR) build/vl_tb_soc_flash/Vtb_soc_boot

clean:
	rm -rf $(BUILD)
