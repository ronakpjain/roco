# roco_cpu
#
# Requires: verible, iverilog, verilator, yosys and a RISC-V ELF toolchain
# for software builds (riscv64-elf-gcc).

RTL_DIR := rtl
SIM_DIR := sim
SW_DIR := sw
BUILD_DIR := build

VERIBLE_FORMAT := verible-verilog-format
VERIBLE_SYNTAX := verible-verilog-syntax
VERILATOR := verilator
DOXYGEN ?= doxygen
SIM ?= verilator
ifeq ($(SIM),verilator)
CORE_SIM := $(BUILD_DIR)/vl_tb_core/tb_core_vl
SOC_SIM := $(BUILD_DIR)/vl_tb_soc/tb_soc_vl
# Separate top-level parameterizations so the UART divisor, mtime timebase
# and SDRAM timing all see the same CLK_HZ/MEM_CLK_HZ as the clock generator.
CLK48_SIM := $(BUILD_DIR)/vl_tb_soc_clk48/tb_soc_clk48_vl
CLK64_SIM := $(BUILD_DIR)/vl_tb_soc_clk64/tb_soc_clk64_vl
CORE_SIM_DEP := $(CORE_SIM)
SOC_SIM_DEP := $(SOC_SIM)
else
CORE_SIM := $(VVP) $(BUILD_DIR)/tb_core.vvp
SOC_SIM := $(VVP) $(BUILD_DIR)/tb_soc.vvp
CORE_SIM_DEP := $(BUILD_DIR)/tb_core.vvp
SOC_SIM_DEP := $(BUILD_DIR)/tb_soc.vvp
endif
export CORE_SIM_CMD = $(CORE_SIM)
export SOC_SIM_CMD = $(SOC_SIM)

IVERILOG := iverilog
VVP := vvp
PYTHON := python3
YOSYS := yosys
NEXTPNR := nextpnr-ecp5
ECPPACK := ecppack
RISCV ?= $(shell command -v riscv64-elf-gcc >/dev/null 2>&1 && echo riscv64-elf \
	|| (test -x /opt/homebrew/opt/riscv64-elf-gcc/bin/riscv64-elf-gcc \
	    && echo /opt/homebrew/opt/riscv64-elf-gcc/bin/riscv64-elf) || echo riscv64-elf)

ROCO_DIR ?= ../cc
ROCO_AS ?= $(ROCO_DIR)/build/roco_as
ROCO_LD ?= $(ROCO_DIR)/build/roco_ld
ROCO_CC ?= $(ROCO_DIR)/build/roco_cc
# Directed hardware tests stay at -O0 so each instruction pattern is
# exercised exactly as written. Override for an optimized build, e.g.
# make test_vector_c ROCO_CCFLAGS=-O2.
ROCO_CCFLAGS ?= -O0
CCFLAGS_STAMP := $(BUILD_DIR)/roco_ccflags

FORMAT_FLAGS := --flagfile=.verible-verilog-format

RTL_SV := $(shell find $(RTL_DIR) -name '*.sv')
# The board top contains the ECP5 PLL primitive, which simulation does not model.
SIM_RTL := $(filter-out $(RTL_DIR)/roco_top.sv,$(RTL_SV))
RTL_SVH := $(shell find $(RTL_DIR) -name '*.svh')
SIM_SV := $(shell find $(SIM_DIR) -name '*.sv')
FORMAL_SV := $(shell find formal -name '*.sv')
FORMAL_SVH := $(shell find formal -name '*.svh')
ALL_SV := $(RTL_SV) $(SIM_SV) $(FORMAL_SV)
ALL_SVH := $(RTL_SVH) $(FORMAL_SVH) sim/sdram_phy_model.svh

# Yosys reads an explicit, checked-in source list instead of find order; see
# rtl/synth.f. Paths in the manifest are relative to this directory. One parse
# feeds both the check below and read_verilog: drop # comments (whole-line or
# trailing) and blank lines, nothing else.
SYNTH_MANIFEST := rtl/synth.f
SYNTH_SV := $(shell sed -e 's/[[:space:]]*\#.*//' -e 's/[[:space:]]*$$//' -e '/^$$/d' $(SYNTH_MANIFEST))

# The manifest has to name exactly the RTL the rest of the tree compiles, once
# each: a source missing from it would silently leave the netlist, and an entry
# it does not have would ship RTL no testbench ever saw. $(sort) removes
# duplicates, so the repeated words are found separately.
SYNTH_SV_SORTED := $(sort $(SYNTH_SV))
RTL_SV_SORTED := $(sort $(RTL_SV))
SYNTH_SV_MISSING := $(filter-out $(RTL_SV_SORTED),$(SYNTH_SV_SORTED))
SYNTH_SV_EXTRA := $(filter-out $(SYNTH_SV_SORTED),$(RTL_SV_SORTED))
SYNTH_SV_DUPES := $(strip $(foreach f,$(SYNTH_SV_SORTED),$(if $(word 2,$(filter $(f),$(SYNTH_SV))),$(f))))
RTL_SV_DUPES := $(strip $(foreach f,$(RTL_SV_SORTED),$(if $(word 2,$(filter $(f),$(RTL_SV))),$(f))))

.PHONY: all format format_check syntax lint docs rtl_docs docs_check hooks clean test_core test_isa test_mm test_vm test_muldiv test_muldiv_core test_atomic test_vector test_vector_c test_irq test_sdram test_bus test_soc test_warm_boot test_isa_soc test_boot test_smp synth synth_check timing timing_eval timing_eval_test bitstream diamond-bitstream formal_check formal_list

all: format_check syntax lint docs_check formal_check

# Regenerate the RTL reference before Doxygen renders it. The generated
# Markdown lives under build/ and is never checked in.
.PHONY: rtl_docs
rtl_docs: | build
	$(PYTHON) scripts/gen_rtl_docs.py

.PHONY: docs_check
docs_check:
	$(PYTHON) scripts/gen_rtl_docs.py --check

.PHONY: docs
docs: rtl_docs
	$(DOXYGEN) Doxyfile

format:
	$(VERIBLE_FORMAT) $(FORMAT_FLAGS) --inplace $(ALL_SV) $(ALL_SVH)

format_check:
	@status=0; \
	for f in $(ALL_SV) $(ALL_SVH); do \
		$(VERIBLE_FORMAT) $(FORMAT_FLAGS) --verify $$f || status=1; \
	done; \
	exit $$status

syntax:
	$(VERIBLE_SYNTAX) --error_limit=20 $(ALL_SV) $(RTL_SVH)

formal_check:
	$(PYTHON) formal/run.py --check
	$(VERIBLE_SYNTAX) --error_limit=20 $(FORMAL_SV)

formal_list:
	$(PYTHON) formal/run.py --list

# Treat all enabled lint warnings as errors; also check unconnected pins.
LINT_FLAGS := --lint-only --Wall -Werror-PINNOCONNECT

VL_FLAGS := --binary --timing -j 4 -Wno-fatal -I$(RTL_DIR)/common

lint:
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module roco_cpu $(SIM_RTL)
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module sdram_ctrl $(SIM_RTL)
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module roco_soc $(SIM_RTL)
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module axi4_xbar rtl/bus/axi4_xbar.sv rtl/bus/axi4_register_slice.sv
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module axi4_sdram_adapter rtl/bus/axi4_sdram_adapter.sv
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module axi4_apb_bridge rtl/bus/axi4_apb_bridge.sv
	$(VERILATOR) $(LINT_FLAGS) -I$(RTL_DIR)/common \
		--top-module axi_cdc_bridge rtl/bus/axi_cdc_bridge.sv

hooks:
	git config core.hooksPath .githooks
	@echo "pre-commit hook enabled"

build:
	mkdir -p $(BUILD_DIR)

# Directed assembly tests use the sibling roco_cc toolchain.
$(ROCO_AS) $(ROCO_LD):
	cmake -S $(ROCO_DIR) -B $(ROCO_DIR)/build
	cmake --build $(ROCO_DIR)/build

.PHONY: roco_tools
roco_tools:
	cmake -S $(ROCO_DIR) -B $(ROCO_DIR)/build
	cmake --build $(ROCO_DIR)/build

.PHONY: FORCE
FORCE:

# Rebuild C outputs when ROCO_CCFLAGS changes without touching them when it
# does not. The final test run then matches the requested optimization level.
$(CCFLAGS_STAMP): FORCE | build
	@printf '%s\n' "$(ROCO_CCFLAGS)" > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

$(BUILD_DIR)/%.o: sw/tests/%.S $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/%.elf: $(BUILD_DIR)/%.o $(ROCO_LD) | build
	$(ROCO_LD) -o $@ --binary $(BUILD_DIR)/$*.bin --hex $(BUILD_DIR)/$*.hex \
		--map $(BUILD_DIR)/$*.map $<

$(BUILD_DIR)/%.hex: $(BUILD_DIR)/%.elf
	@test -f $@ || $(ROCO_LD) -o $(BUILD_DIR)/$*.elf --binary $(BUILD_DIR)/$*.bin \
		--hex $@ --map $(BUILD_DIR)/$*.map $(BUILD_DIR)/$*.o

.PHONY: test_redirect
test_redirect: $(BUILD_DIR)/redirect.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/redirect.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/redirect.hex

.PHONY: test_trap_pipeline
test_trap_pipeline: $(BUILD_DIR)/trap_pipeline.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/trap_pipeline.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/trap_pipeline.hex

.PHONY: test_satp_fetch
test_satp_fetch: $(BUILD_DIR)/satp_fetch.hex $(BUILD_DIR)/fetch_page_boundary.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/satp_fetch.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/satp_fetch.hex
	$(CORE_SIM) +hex=$(BUILD_DIR)/fetch_page_boundary.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/fetch_page_boundary.hex

$(BUILD_DIR)/vector_c.s: sw/vector/main.c $(ROCO_CC) $(CCFLAGS_STAMP) | build
	$(ROCO_CC) $(ROCO_CCFLAGS) -S -o $@ $<

$(BUILD_DIR)/vector_c-main.o: $(BUILD_DIR)/vector_c.s $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/vector_c-crt0.o: sw/vector/crt0.S $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/vector_c.elf: $(BUILD_DIR)/vector_c-crt0.o $(BUILD_DIR)/vector_c-main.o $(ROCO_LD) | build
	$(ROCO_LD) -o $@ --binary $(BUILD_DIR)/vector_c.bin --hex $(BUILD_DIR)/vector_c.hex \
		--map $(BUILD_DIR)/vector_c.map $(BUILD_DIR)/vector_c-crt0.o $(BUILD_DIR)/vector_c-main.o

.PHONY: test_vector_start
test_vector_start: $(BUILD_DIR)/vector_start.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector_start.hex +max_cycles=100000
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector_start.hex +max_cycles=100000

.PHONY: test_atomic_order
test_atomic_order: $(BUILD_DIR)/atomic_order.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/atomic_order.hex +max_cycles=100000
	$(SOC_SIM) +hex=$(BUILD_DIR)/atomic_order.hex +max_cycles=100000 +check_atomic_order

$(BUILD_DIR)/hello_boot.s: sw/hello/boot.c sw/hello/roco_io.h $(ROCO_CC) $(CCFLAGS_STAMP) | build
	$(ROCO_CC) $(ROCO_CCFLAGS) -S -o $@ $<

$(BUILD_DIR)/hello_boot-main.o: $(BUILD_DIR)/hello_boot.s $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/hello_boot.elf: $(BUILD_DIR)/hello-crt0.o $(BUILD_DIR)/hello_boot-main.o $(BUILD_DIR)/hello-io.o $(ROCO_LD) | build
	$(ROCO_LD) -o $@ --binary $(BUILD_DIR)/hello_boot.bin --hex $(BUILD_DIR)/hello_boot.hex \
		--map $(BUILD_DIR)/hello_boot.map $(BUILD_DIR)/hello-crt0.o $(BUILD_DIR)/hello_boot-main.o $(BUILD_DIR)/hello-io.o

$(BUILD_DIR)/hello_boot.bin: $(BUILD_DIR)/hello_boot.elf
	@test -f $@ || $(ROCO_LD) -o $(BUILD_DIR)/hello_boot.elf --binary $@ \
		--hex $(BUILD_DIR)/hello_boot.hex --map $(BUILD_DIR)/hello_boot.map \
		$(BUILD_DIR)/hello-crt0.o $(BUILD_DIR)/hello_boot-main.o $(BUILD_DIR)/hello-io.o

$(BUILD_DIR)/hello_boot.packet.hex: $(BUILD_DIR)/hello_boot.bin | build
	$(PYTHON) scripts/boot.py --bin $< --emit-hex $@

$(BUILD_DIR)/hello.s: sw/hello/main.c sw/hello/roco_io.h $(ROCO_CC) $(CCFLAGS_STAMP) | build
	$(ROCO_CC) $(ROCO_CCFLAGS) -S -o $@ $<

$(BUILD_DIR)/hello-main.o: $(BUILD_DIR)/hello.s $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/hello-crt0.o: sw/crt0.S $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/hello-io.o: sw/hello/roco_io.S $(ROCO_AS) | build
	$(ROCO_AS) -o $@ $<

$(BUILD_DIR)/hello.elf: $(BUILD_DIR)/hello-crt0.o $(BUILD_DIR)/hello-main.o $(BUILD_DIR)/hello-io.o $(ROCO_LD) | build
	$(ROCO_LD) -o $@ --binary $(BUILD_DIR)/hello.bin --hex $(BUILD_DIR)/hello.hex \
		--map $(BUILD_DIR)/hello.map $(BUILD_DIR)/hello-crt0.o $(BUILD_DIR)/hello-main.o $(BUILD_DIR)/hello-io.o

$(BUILD_DIR)/hello.bin: $(BUILD_DIR)/hello.elf
	@test -f $@ || $(ROCO_LD) -o $(BUILD_DIR)/hello.elf --binary $@ \
		--hex $(BUILD_DIR)/hello.hex --map $(BUILD_DIR)/hello.map \
		$(BUILD_DIR)/hello-crt0.o $(BUILD_DIR)/hello-main.o $(BUILD_DIR)/hello-io.o

$(BUILD_DIR)/hello.packet.hex: $(BUILD_DIR)/hello.bin | build
	$(PYTHON) scripts/boot.py --bin $< --emit-hex $@

$(BUILD_DIR)/vl_tb_core/tb_core_vl: $(SIM_RTL) $(RTL_SVH) sim/tb_core.sv sim/cpi_monitor.sv | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_core -Mdir $(BUILD_DIR)/vl_tb_core \
		-o tb_core_vl sim/tb_core.sv sim/cpi_monitor.sv $(SIM_RTL)

$(BUILD_DIR)/vl_tb_soc/tb_soc_vl: $(SIM_RTL) $(RTL_SVH) sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_soc -Mdir $(BUILD_DIR)/vl_tb_soc \
		-o tb_soc_vl sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv $(SIM_RTL)

# Parameterized 48/96 and 64/96 builds for the clock-ratio benchmark. The
# default tb_soc binary above stays at 96/96 and remains the normal test path.
$(CLK48_SIM): $(SIM_RTL) $(RTL_SVH) sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_soc -GCLK_HZ=48000000 -GMEM_CLK_HZ=96000000 \
		-Mdir $(BUILD_DIR)/vl_tb_soc_clk48 -o tb_soc_clk48_vl \
		sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv $(SIM_RTL)

$(CLK64_SIM): $(SIM_RTL) $(RTL_SVH) sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_soc -GCLK_HZ=64000000 -GMEM_CLK_HZ=96000000 \
		-Mdir $(BUILD_DIR)/vl_tb_soc_clk64 -o tb_soc_clk64_vl \
		sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv $(SIM_RTL)

$(BUILD_DIR)/tb_core.vvp: $(SIM_RTL) $(RTL_SVH) sim/tb_core.sv sim/cpi_monitor.sv | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -s tb_core -o $@ sim/tb_core.sv sim/cpi_monitor.sv $(SIM_RTL)

$(BUILD_DIR)/tb_muldiv.vvp: rtl/core/roco_cpu_divider.sv rtl/core/roco_cpu_mul_prod.sv \
	rtl/core/roco_cpu_mul_term.sv rtl/core/roco_cpu_mul_sum.sv \
	rtl/core/roco_cpu_mul_finish.sv sim/tb_muldiv.sv | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -s tb_muldiv -o $@ \
		sim/tb_muldiv.sv rtl/core/roco_cpu_divider.sv rtl/core/roco_cpu_mul_prod.sv \
		rtl/core/roco_cpu_mul_term.sv rtl/core/roco_cpu_mul_sum.sv \
		rtl/core/roco_cpu_mul_finish.sv

test_muldiv: $(BUILD_DIR)/tb_muldiv.vvp
	$(VVP) $(BUILD_DIR)/tb_muldiv.vvp

$(BUILD_DIR)/tb_sdram_ctrl.vvp: rtl/mem/sdram_ctrl.sv rtl/mem/sdram_cmd_decode.sv sim/sdram_model.sv sim/tb_sdram_ctrl.sv sim/sdram_phy_model.svh | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -Isim -o $@ \
		sim/tb_sdram_ctrl.sv rtl/mem/sdram_ctrl.sv rtl/mem/sdram_cmd_decode.sv sim/sdram_model.sv

$(BUILD_DIR)/tb_mem_arbiter.vvp: rtl/mem/mem_arbiter.sv sim/tb_mem_arbiter.sv | build
	$(IVERILOG) -g2012 -s tb_mem_arbiter -o $@ $^

$(BUILD_DIR)/vl_tb_axi4_xbar/Vtb_axi4_xbar: rtl/bus/axi4_xbar.sv rtl/bus/axi4_register_slice.sv sim/tb_axi4_xbar.sv rtl/common/axi4_defs.svh | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_axi4_xbar -Mdir $(BUILD_DIR)/vl_tb_axi4_xbar $(filter %.sv,$^)

$(BUILD_DIR)/vl_tb_axi4_sdram_adapter/Vtb_axi4_sdram_adapter: rtl/bus/axi4_sdram_adapter.sv rtl/mem/sdram_ctrl.sv rtl/mem/sdram_cmd_decode.sv sim/sdram_model.sv sim/tb_axi4_sdram_adapter.sv rtl/common/axi4_defs.svh | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_axi4_sdram_adapter -Mdir $(BUILD_DIR)/vl_tb_axi4_sdram_adapter $(filter %.sv,$^)

$(BUILD_DIR)/vl_tb_axi4_apb_bridge/Vtb_axi4_apb_bridge: rtl/bus/axi4_apb_bridge.sv sim/tb_axi4_apb_bridge.sv rtl/common/axi4_defs.svh | build
	$(VERILATOR) $(VL_FLAGS) --top-module tb_axi4_apb_bridge -Mdir $(BUILD_DIR)/vl_tb_axi4_apb_bridge $(filter %.sv,$^)

$(BUILD_DIR)/tb_roco_apb_peripherals.vvp: rtl/periph/roco_apb_peripherals.sv sim/tb_roco_apb_peripherals.sv | build
	$(IVERILOG) -g2012 -s tb_roco_apb_peripherals -o $@ $^

test_bus: $(BUILD_DIR)/vl_tb_axi4_xbar/Vtb_axi4_xbar $(BUILD_DIR)/vl_tb_axi4_sdram_adapter/Vtb_axi4_sdram_adapter $(BUILD_DIR)/vl_tb_axi4_apb_bridge/Vtb_axi4_apb_bridge $(BUILD_DIR)/tb_roco_apb_peripherals.vvp
	$(BUILD_DIR)/vl_tb_axi4_xbar/Vtb_axi4_xbar
	$(BUILD_DIR)/vl_tb_axi4_sdram_adapter/Vtb_axi4_sdram_adapter
	$(BUILD_DIR)/vl_tb_axi4_apb_bridge/Vtb_axi4_apb_bridge
	$(VVP) $(BUILD_DIR)/tb_roco_apb_peripherals.vvp

$(BUILD_DIR)/tb_sdram_io.vvp: rtl/mem/sdram_ctrl.sv rtl/mem/sdram_cmd_decode.sv sim/sdram_model.sv sim/tb_sdram_ctrl.sv sim/sdram_phy_model.svh | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -Isim -s tb_sdram_ctrl -Ptb_sdram_ctrl.IO_REG=1 -o $@ $(filter %.sv,$^)

$(BUILD_DIR)/tb_sdram_bringup.vvp: rtl/mem/sdram_ctrl.sv rtl/mem/sdram_cmd_decode.sv sim/sdram_model.sv sim/tb_sdram_ctrl.sv sim/sdram_phy_model.svh | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -Isim -s tb_sdram_ctrl -Ptb_sdram_ctrl.IO_REG=1 -Ptb_sdram_ctrl.CLK_HZ=48000000 -o $@ $(filter %.sv,$^)

test_sdram: $(BUILD_DIR)/tb_sdram_bringup.vvp $(BUILD_DIR)/tb_sdram_io.vvp $(BUILD_DIR)/tb_sdram_ctrl.vvp $(BUILD_DIR)/tb_mem_arbiter.vvp
	$(VVP) $(BUILD_DIR)/tb_sdram_ctrl.vvp
	$(VVP) $(BUILD_DIR)/tb_sdram_io.vvp
	$(VVP) $(BUILD_DIR)/tb_sdram_bringup.vvp
	$(VVP) $(BUILD_DIR)/tb_mem_arbiter.vvp

$(BUILD_DIR)/tb_mmu.vvp: $(RTL_SV) sim/tb_mmu.sv | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -s tb_mmu -o $@ sim/tb_mmu.sv $(SIM_RTL)

test_muldiv_core: $(BUILD_DIR)/muldiv.hex $(CORE_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/muldiv.hex

$(BUILD_DIR)/tb_dcache.vvp: rtl/mem/dcache.sv sim/tb_dcache.sv | build
	$(IVERILOG) -g2012 -s tb_dcache -o $@ $^

.PHONY: test_dcache
test_dcache: $(BUILD_DIR)/tb_dcache.vvp
	$(VVP) $<

$(BUILD_DIR)/tb_dcache_liveness.vvp: rtl/mem/dcache.sv sim/tb_dcache_liveness.sv | build
	$(IVERILOG) -g2012 -s tb_dcache_liveness -o $@ $^

# Same checks at the unit testbench geometry (4 words per line, 256 lines).
$(BUILD_DIR)/tb_dcache_liveness_unit.vvp: rtl/mem/dcache.sv sim/tb_dcache_liveness.sv | build
	$(IVERILOG) -g2012 -s tb_dcache_liveness -Ptb_dcache_liveness.LINE_WORDS=4 \
		-Ptb_dcache_liveness.NUM_LINES=256 -o $@ rtl/mem/dcache.sv sim/tb_dcache_liveness.sv

.PHONY: test_dcache_liveness
test_dcache_liveness: $(BUILD_DIR)/tb_dcache_liveness.vvp $(BUILD_DIR)/tb_dcache_liveness_unit.vvp
	$(VVP) $(BUILD_DIR)/tb_dcache_liveness.vvp
	$(VVP) $(BUILD_DIR)/tb_dcache_liveness_unit.vvp

$(BUILD_DIR)/tb_regfile.vvp: rtl/core/roco_cpu_regfile.sv sim/tb_regfile.sv | build
	$(IVERILOG) -g2012 -s tb_regfile -o $@ $^

.PHONY: test_regfile
test_regfile: $(BUILD_DIR)/tb_regfile.vvp
	$(VVP) $<

$(BUILD_DIR)/tb_vec_regs.vvp: rtl/core/roco_cpu_vec.sv sim/tb_vec_regs.sv | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -s tb_vec_regs -o $@ $^

.PHONY: test_vector_regs
test_vector_regs: $(BUILD_DIR)/tb_vec_regs.vvp
	$(VVP) $<

test_vector: $(BUILD_DIR)/vector.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector.hex

test_vector_c: $(BUILD_DIR)/vector_c.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector_c.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector_c.hex

.PHONY: test_vector_irq
test_vector_irq: $(BUILD_DIR)/vector_irq.hex $(BUILD_DIR)/vector_prepare_irq.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector_irq.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector_irq.hex
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector_prepare_irq.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector_prepare_irq.hex

.PHONY: test_vector_fence
test_vector_fence: $(BUILD_DIR)/vector_fence.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector_fence.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector_fence.hex

test_atomic: $(BUILD_DIR)/atomic.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/atomic.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/atomic.hex

.PHONY: test_atomic_mmio
test_atomic_mmio: $(BUILD_DIR)/mmio_loads.hex $(BUILD_DIR)/atomic_mmio.hex $(SOC_SIM_DEP)
	$(SOC_SIM) +hex=$(BUILD_DIR)/atomic_mmio.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/mmio_loads.hex

.PHONY: test_smp test_smp_hammer test_smp_amorace
test_smp: $(BUILD_DIR)/smp_bringup.hex $(SOC_SIM_DEP)
	$(SOC_SIM) +hex=$(BUILD_DIR)/smp_bringup.hex
test_smp_hammer: $(BUILD_DIR)/smp_hammer.hex $(SOC_SIM_DEP)
	$(SOC_SIM) +hex=$(BUILD_DIR)/smp_hammer.hex
test_smp_amorace: $(BUILD_DIR)/smp_amorace.hex $(SOC_SIM_DEP)
	$(SOC_SIM) +hex=$(BUILD_DIR)/smp_amorace.hex

.PHONY: test_csr_intent
test_csr_intent: $(BUILD_DIR)/counter_retire.hex $(BUILD_DIR)/csr_intent.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/csr_intent.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/csr_intent.hex
	$(CORE_SIM) +hex=$(BUILD_DIR)/counter_retire.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/counter_retire.hex

test_irq: $(BUILD_DIR)/interrupt.hex $(CORE_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/interrupt.hex +irq_after=300

.PHONY: test_vectored_irq
test_vectored_irq: $(BUILD_DIR)/vectored_irq.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vectored_irq.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vectored_irq.hex

test_mm: $(BUILD_DIR)/tb_mmu.vvp
	$(VVP) $(BUILD_DIR)/tb_mmu.vvp

$(BUILD_DIR)/tb_soc.vvp: $(RTL_SV) sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -o $@ \
		sim/tb_soc.sv sim/cpi_monitor.sv sim/sdram_model.sv $(SIM_RTL)

$(BUILD_DIR)/tb_icache.vvp: rtl/mem/icache.sv sim/tb_icache.sv | build
	$(IVERILOG) -g2012 -s tb_icache -o $@ $^

test_soc: $(BUILD_DIR)/basic.hex $(BUILD_DIR)/counter_clear.hex $(BUILD_DIR)/csr_irq_order.hex $(BUILD_DIR)/fetch_boundary.hex $(SOC_SIM_DEP) $(BUILD_DIR)/tb_icache.vvp
	$(VVP) $(BUILD_DIR)/tb_icache.vvp
	$(SOC_SIM) +hex=$(BUILD_DIR)/basic.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/counter_clear.hex +check_counter_clear
	$(SOC_SIM) +hex=$(BUILD_DIR)/csr_irq_order.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/fetch_boundary.hex

.PHONY: test_warm_boot
test_warm_boot: $(BUILD_DIR)/warm_boot.hex $(SOC_SIM_DEP)
	$(SOC_SIM) +hex=$(BUILD_DIR)/warm_boot.hex +max_cycles=400000

test_isa_soc: $(BUILD_DIR)/tb_soc.vvp
	./scripts/get_riscv_tests.sh
	$(PYTHON) scripts/run_isa_tests.py --sim soc --riscv-prefix $(RISCV)-
	$(PYTHON) scripts/run_isa_tests.py --sim soc --riscv-prefix $(RISCV)- --suite rv32um
	$(PYTHON) scripts/run_isa_tests.py --sim soc --riscv-prefix $(RISCV)- --suite rv32ua

BOOT_SIM := $(BUILD_DIR)/vl_tb_soc_boot/Vtb_soc_boot
BOOT_SIM_SRC := $(SIM_RTL) $(RTL_SVH) sim/sdram_phy_model.svh sim/tb_soc_boot.sv sim/sdram_model.sv sim/spi_nor_model.sv sim/uart_console.cpp
$(BOOT_SIM): $(BOOT_SIM_SRC) | build
	$(VERILATOR) $(VL_FLAGS) -Isim --top-module tb_soc_boot -Mdir $(BUILD_DIR)/vl_tb_soc_boot $(filter %.sv,$^) $(abspath $(filter %.cpp,$^))

BRINGUP_SIM := $(BUILD_DIR)/vl_tb_bringup/Vtb_soc_boot
$(BRINGUP_SIM): $(BOOT_SIM_SRC) | build
	$(VERILATOR) $(VL_FLAGS) -Isim --top-module tb_soc_boot -GCLK_HZ=48000000 -GIO_REG=1 -GFLASH_ENABLE=1 -Mdir $(BUILD_DIR)/vl_tb_bringup $(filter %.sv,$^) $(abspath $(filter %.cpp,$^))

.PHONY: test_bringup
test_bringup: $(BRINGUP_SIM) $(BUILD_DIR)/hello_boot.packet.hex
	$(BRINGUP_SIM) +flash=$(BUILD_DIR)/hello_boot.packet.hex
	$(BRINGUP_SIM) +packet=$(BUILD_DIR)/hello_boot.packet.hex

FLASH_SIM := $(BUILD_DIR)/vl_tb_soc_flash/Vtb_soc_boot
$(FLASH_SIM): $(BOOT_SIM_SRC) | build
	$(VERILATOR) $(VL_FLAGS) -Isim --top-module tb_soc_boot -GFLASH_ENABLE=1 -Mdir $(BUILD_DIR)/vl_tb_soc_flash $(filter %.sv,$^) $(abspath $(filter %.cpp,$^))

$(BUILD_DIR)/bad_crc.packet.hex: $(BUILD_DIR)/hello_boot.packet.hex
	$(PYTHON) -c 'import pathlib, sys; data = pathlib.Path(sys.argv[1]).read_text().splitlines(); data[12] = f"{int(data[12], 16) ^ 1:02x}"; pathlib.Path(sys.argv[2]).write_text("\n".join(data) + "\n")' $< $@

$(BUILD_DIR)/tb_spi_flash.vvp: rtl/periph/roco_spi_flash.sv rtl/periph/roco_flash_boot.sv \
		rtl/periph/uart_boot.sv sim/spi_nor_model.sv sim/tb_spi_flash.sv | build
	$(IVERILOG) -g2012 -s tb_spi_flash -o $@ $^

.PHONY: test_flash
test_flash: $(BUILD_DIR)/tb_spi_flash.vvp $(FLASH_SIM) $(BUILD_DIR)/hello_boot.packet.hex $(BUILD_DIR)/bad_crc.packet.hex
	$(VVP) $(BUILD_DIR)/tb_spi_flash.vvp
	$(FLASH_SIM) +flash=$(BUILD_DIR)/hello_boot.packet.hex
	$(FLASH_SIM) +packet=$(BUILD_DIR)/hello_boot.packet.hex
	$(FLASH_SIM) +flash=$(BUILD_DIR)/bad_crc.packet.hex +packet=$(BUILD_DIR)/hello_boot.packet.hex
	$(FLASH_SIM) +uart-recovery +flash=$(BUILD_DIR)/hello_boot.packet.hex +packet=$(BUILD_DIR)/hello_boot.packet.hex

$(BUILD_DIR)/tb_uart_boot_restart.vvp: rtl/periph/uart_boot.sv sim/tb_uart_boot_restart.sv | build
	$(IVERILOG) -g2012 -s tb_uart_boot_restart -o $@ $^

test_boot: $(BUILD_DIR)/hello_boot.packet.hex $(BOOT_SIM) $(BUILD_DIR)/tb_uart_boot_restart.vvp test_boot_reload
	$(VVP) $(BUILD_DIR)/tb_uart_boot_restart.vvp
	$(BOOT_SIM) +packet=$(BUILD_DIR)/hello_boot.packet.hex

.PHONY: test_hello
test_hello: $(BUILD_DIR)/hello.packet.hex $(BOOT_SIM)
	$(BOOT_SIM) +packet=$(BUILD_DIR)/hello.packet.hex

$(BUILD_DIR)/tb_compare.vvp: rtl/core/roco_cpu_compare.sv rtl/core/roco_cpu_sub_pair.sv rtl/core/roco_cpu_addsub.sv sim/tb_compare.sv | build
	$(IVERILOG) -g2012 -s tb_compare -o $@ $^

$(BUILD_DIR)/tb_alu.vvp: rtl/core/roco_cpu_alu.sv rtl/core/roco_cpu_addsub.sv rtl/core/roco_cpu_compare.sv sim/tb_alu.sv | build
	$(IVERILOG) -g2012 -I$(RTL_DIR)/common -s tb_alu -o $@ $^

test_core: $(BUILD_DIR)/basic.hex $(BUILD_DIR)/csr_irq_order.hex $(CORE_SIM_DEP) $(BUILD_DIR)/tb_compare.vvp $(BUILD_DIR)/tb_alu.vvp
	$(VVP) $(BUILD_DIR)/tb_alu.vvp
	$(VVP) $(BUILD_DIR)/tb_compare.vvp
	$(CORE_SIM) +hex=$(BUILD_DIR)/basic.hex
	$(CORE_SIM) +hex=$(BUILD_DIR)/csr_irq_order.hex

$(BUILD_DIR)/tb_vec_reduce.vvp: rtl/core/roco_cpu_vec_reduce.sv sim/tb_vec_reduce.sv | build
	$(IVERILOG) -g2012 -s tb_vec_reduce -o $@ $^

.PHONY: test_vector_reduce
test_vector_reduce: $(BUILD_DIR)/tb_vec_reduce.vvp
	$(VVP) $<

.PHONY: test_vector_retire
test_vector_retire: $(BUILD_DIR)/vector_retire.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vector_retire.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vector_retire.hex

.PHONY: test_cpi
test_cpi: $(BUILD_DIR)/cpi_jalr.hex $(BUILD_DIR)/cpi_vm.hex $(BUILD_DIR)/cpi_forward.hex $(BUILD_DIR)/cpi_vector.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(PYTHON) scripts/run_cpi_tests.py

# Compare identical workloads with the core at 48 or 64 MHz against the
# unchanged 96 MHz memory clock. Each mode uses a binary compiled with the
# matching CLK_HZ/MEM_CLK_HZ parameters, not a runtime clock override.
ifeq ($(SIM),verilator)
.PHONY: test_clock_bench
test_clock_bench: $(BUILD_DIR)/perf_mem.hex $(BUILD_DIR)/cpi_jalr.hex $(BUILD_DIR)/cpi_vm.hex $(BUILD_DIR)/cpi_forward.hex $(BUILD_DIR)/cpi_vector.hex $(CLK48_SIM) $(CLK64_SIM) $(SOC_SIM_DEP)
	$(PYTHON) scripts/run_clock_bench.py --sim48 $(CLK48_SIM) --sim64 $(CLK64_SIM) --sim96 $(SOC_SIM)
else
.PHONY: test_clock_bench
test_clock_bench:
	@echo "test_clock_bench requires SIM=verilator"; exit 1
endif

test_vm: $(BUILD_DIR)/vm.hex $(CORE_SIM_DEP) $(SOC_SIM_DEP)
	$(CORE_SIM) +hex=$(BUILD_DIR)/vm.hex
	$(SOC_SIM) +hex=$(BUILD_DIR)/vm.hex

test_isa: $(BUILD_DIR)/tb_core.vvp
	./scripts/get_riscv_tests.sh
	$(PYTHON) scripts/run_isa_tests.py --riscv-prefix $(RISCV)-
	$(PYTHON) scripts/run_isa_tests.py --riscv-prefix $(RISCV)- --suite rv32um
	$(PYTHON) scripts/run_isa_tests.py --riscv-prefix $(RISCV)- --suite rv32ua

synth: synth_check $(BUILD_DIR)/roco.json

# Runs on every `make synth`, even when build/roco.json is already current:
# deleting a source removes it from $(RTL_SV) but leaves the cached netlist
# newer than every remaining prerequisite, so a check inside the netlist
# recipe would never fire. Missing, extra and repeated entries are hard
# errors. The netlist target also asks for this guard as an order-only
# prerequisite, so a rebuild never reaches Yosys before the guard passes,
# including a direct `make build/roco.json` or a parallel make.
synth_check:
	@if [ -n '$(SYNTH_SV_DUPES)' ]; then \
		echo "error: $(SYNTH_MANIFEST) lists these sources more than once: $(SYNTH_SV_DUPES)" >&2; \
		exit 1; \
	fi
	@if [ -n '$(RTL_SV_DUPES)' ]; then \
		echo "error: $(RTL_DIR) discovery returned these sources more than once: $(RTL_SV_DUPES)" >&2; \
		exit 1; \
	fi
	@if [ -n '$(SYNTH_SV_MISSING)' ]; then \
		echo "error: $(SYNTH_MANIFEST) lists sources that are not in the $(RTL_DIR) source set: $(SYNTH_SV_MISSING)" >&2; \
		exit 1; \
	fi
	@if [ -n '$(SYNTH_SV_EXTRA)' ]; then \
		echo "error: $(SYNTH_MANIFEST) is missing RTL found under $(RTL_DIR): $(SYNTH_SV_EXTRA)" >&2; \
		exit 1; \
	fi

# Source order is part of synthesis: Yosys autoname names generated cells in
# elaboration order, and those names feed nextpnr packing and placement, so a
# netlist built from a different read order is a different netlist. rtl/synth.f
# pins the order; it must list exactly the .sv files under rtl/ that everything
# else compiles, so a stray file cannot drop out of or sneak into the bitstream.
# Prerequisites keep a stale netlist from surviving edits to the list, this
# Makefile or the RTL headers.
$(BUILD_DIR)/roco.json: Makefile $(SYNTH_MANIFEST) $(RTL_SV) $(RTL_SVH) | synth_check build
	$(YOSYS) -p "read_verilog -sv $(BOARD_DEFINES) -I$(RTL_DIR)/common $(SYNTH_SV); synth_ecp5 -top roco_top -json $@"

# Share routing settings between timing measurements and the shipped bitstream.
PNR_SEED ?= 98
PNR_FLAGS ?= --router router2 --placer-heap-timingweight 50 --placer-heap-critexp 3
PNR_FLOORPLAN ?= --pre-place scripts/place_dq_capture.py
PNR_DEVICE ?= --85k
# Diagnostic route: report timing even when the system clock target fails.
TIMING_SEED ?= $(PNR_SEED)
timing: $(BUILD_DIR)/roco.json
	$(NEXTPNR) $(PNR_DEVICE) --package CABGA381 --speed 6 $(PNR_FLAGS) $(PNR_FLOORPLAN) \
		--json $< --lpf constraints/roco.lpf \
		--textcfg $(BUILD_DIR)/timing_seed$(TIMING_SEED).config \
		--report $(BUILD_DIR)/timing_seed$(TIMING_SEED).json \
		--detailed-timing-report --timing-allow-fail --seed $(TIMING_SEED) \
		--log $(BUILD_DIR)/timing_seed$(TIMING_SEED).log

# Fixed-seed 64 MHz core probe. The core LPF constraint is raised to 64 MHz
# in a temporary copy; clk_mem stays at its real 96 MHz PLL constraint.
TIMING_EVAL_JOBS ?= 2
TIMING_EVAL_TIMEOUT ?= 1800
TIMING_EVAL_OUT ?= $(BUILD_DIR)/timing-eval/sweep/$(shell date -u +%Y%m%dT%H%M%SZ)
timing_eval: $(BUILD_DIR)/roco.json
	$(PYTHON) scripts/timing_eval.py --nextpnr $(NEXTPNR) --netlist $< \
		--out $(TIMING_EVAL_OUT) --jobs $(TIMING_EVAL_JOBS) \
		--timeout $(TIMING_EVAL_TIMEOUT)

timing_eval_test:
	$(PYTHON) scripts/test_timing_eval.py

bitstream: $(BUILD_DIR)/roco.bit

# Keep the conservative board profile isolated from the 96 MHz timing build.
.PHONY: bringup
bringup:
	mkdir -p $(BUILD_DIR)/bringup
	sed 's/NET "clk_mem" 96 MHz/NET "clk_mem" 48 MHz/' constraints/roco.lpf > $(BUILD_DIR)/bringup/roco.lpf
	$(MAKE) bitstream BUILD_DIR=$(BUILD_DIR)/bringup BOARD_DEFINES=-DROCO_BRINGUP BOARD_LPF=$(BUILD_DIR)/bringup/roco.lpf

BOARD_LPF ?= constraints/roco.lpf

# Re-route when a command-line seed or routing flag changes.
.PHONY: force_pnr_options
$(BUILD_DIR)/pnr_options: force_pnr_options | build
	@printf '%s\n' "$(NEXTPNR)" "$(PNR_DEVICE)" "$(PNR_SEED)" "$(PNR_FLAGS)" "$(PNR_FLOORPLAN)" > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@

$(BUILD_DIR)/roco.config: $(BUILD_DIR)/roco.json $(BOARD_LPF) Makefile $(BUILD_DIR)/pnr_options
	$(NEXTPNR) $(PNR_DEVICE) --package CABGA381 --speed 6 $(PNR_FLAGS) $(PNR_FLOORPLAN) \
		--json $(BUILD_DIR)/roco.json --lpf $(BOARD_LPF) \
		--seed $(PNR_SEED) --textcfg $@.tmp \
		--report $(BUILD_DIR)/roco_timing.json --detailed-timing-report \
		--log $(BUILD_DIR)/roco_route.log
	mv $@.tmp $@

$(BUILD_DIR)/roco.bit: $(BUILD_DIR)/roco.config
	$(ECPPACK) --spimode fast-read --svf $(BUILD_DIR)/roco.svf $< $@

# Lattice Diamond batch flow on Hercules (proprietary A/B vs nextpnr).
# One-time Hercules setup first: installer tarball + license.dat (see
# soc/diamond/README.md), then soc/diamond/build.sh there. This target
# syncs sources, runs the container batch flow over SSH, and fetches the
# bitstream plus TRACE/MAP reports back into build/.
DIAMOND_HOST ?= hercules
DIAMOND_WORK ?= roco-diamond
diamond-bitstream: $(RTL_SV) | build
	tar -czf - rtl constraints diamond | ssh $(DIAMOND_HOST) 'rm -rf $(DIAMOND_WORK)/soc && mkdir -p $(DIAMOND_WORK)/soc && tar -xzf - -C $(DIAMOND_WORK)/soc'
	ssh $(DIAMOND_HOST) '$(DIAMOND_WORK)/soc/diamond/run.sh'
	@for suffix in .bit .twr _par.twr .mrp .ncd .prf; do \
		scp -p $(DIAMOND_HOST):$(DIAMOND_WORK)/out/roco_diamond$$suffix $(BUILD_DIR)/ || exit 1; \
	done
	@echo "Diamond artifacts in $(BUILD_DIR)/roco_diamond*"

clean:
	rm -rf $(BUILD_DIR)

$(BUILD_DIR)/tb_if_queue.vvp: rtl/core/roco_cpu_if_stage.sv sim/tb_if_queue.sv | build
	$(IVERILOG) -g2012 -s tb_if_queue -o $@ $^

.PHONY: test_if_queue
$(BUILD_DIR)/tb_if_prediction.vvp: rtl/core/roco_cpu_if_stage.sv rtl/mem/icache.sv sim/tb_if_prediction.sv | build
	$(IVERILOG) -g2012 -s tb_if_prediction -o $@ $^

test_if_queue: $(BUILD_DIR)/tb_if_queue.vvp $(BUILD_DIR)/tb_if_prediction.vvp
	$(VVP) $(BUILD_DIR)/tb_if_queue.vvp
	$(VVP) $(BUILD_DIR)/tb_if_prediction.vvp

$(BUILD_DIR)/boot_reload_%.packet.hex: $(BUILD_DIR)/boot_reload_%.elf
	$(PYTHON) scripts/boot.py --bin $(BUILD_DIR)/boot_reload_$*.bin --emit-hex $@

.PHONY: test_boot_reload
test_boot_reload: $(BUILD_DIR)/boot_reload_first.packet.hex $(BUILD_DIR)/boot_reload_second.packet.hex $(BOOT_SIM)
	$(BOOT_SIM) +packet=$(BUILD_DIR)/boot_reload_first.packet.hex +reload=$(BUILD_DIR)/boot_reload_second.packet.hex
