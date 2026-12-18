# Fast C model of the Roco SoC.
#
# Builds roco-model from every src/*.c file. The CPU execution file
# (src/hart.c) is supplied by the execution side against the headers in
# include/roco_model/. This Makefile is intentionally independent of
# soc/Makefile and os/Makefile so existing Verilator and OS builds are not
# disturbed.

CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra
CPPFLAGS += -Iinclude
LDFLAGS ?=
LDLIBS ?=

BUILD_DIR := build
BIN := roco-model
HELLO_BIN := hello.bin
FLASH_TEST := $(BUILD_DIR)/flash_test

SRCS := $(wildcard src/*.c)
OBJS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SRCS))
MODEL_OBJS := $(filter-out $(BUILD_DIR)/main.o,$(OBJS))
DEPS := $(OBJS:.o=.d)

RISCV_AS ?= $(shell command -v riscv64-elf-as 2>/dev/null)
RISCV_OBJCOPY ?= $(shell command -v riscv64-elf-objcopy 2>/dev/null)

.PHONY: all check clean

all: $(BIN)

WEB := build/web
.PHONY: web serve check-web standalone os-web
standalone: web
	python3 web/freeze.py

check-web: web
	node web/check.mjs

os-web:
	$(MAKE) -C ../../os build/roco_os-console.bin
	mkdir -p $(WEB)
	cp ../../os/build/roco_os-console.bin $(WEB)/os.bin
	python3 web/os_symbols.py

web: $(WEB)/model.mjs $(WEB)/duet.bin $(HELLO_BIN) $(WEB)/topology.json os-web
	cp web/index.html web/*.js web/style.css web/vendor/xterm.* $(HELLO_BIN) $(WEB)/

serve: web
	python3 -m http.server 8080 --bind 127.0.0.1 --directory $(WEB)

WASM_CC ?= $(shell \
	for c in clang /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang; do \
		if command -v "$$c" >/dev/null 2>&1 && "$$c" --target=wasm32 -x c -c -o /dev/null - </dev/null 2>/dev/null; then \
			command -v "$$c"; break; \
		fi; \
	done)
WASM_CXX ?= $(shell \
	for c in clang++ /opt/homebrew/opt/llvm/bin/clang++ /usr/local/opt/llvm/bin/clang++; do \
		if command -v "$$c" >/dev/null 2>&1 && "$$c" --target=wasm32 -x c++ -c -o /dev/null - </dev/null 2>/dev/null; then \
			command -v "$$c"; break; \
		fi; \
	done)
WASM_LD ?= $(shell \
	for l in wasm-ld /opt/homebrew/opt/lld/bin/wasm-ld /opt/homebrew/opt/lld@*/bin/wasm-ld /usr/local/opt/lld/bin/wasm-ld; do \
		if [ -x "$$l" ] || command -v "$$l" >/dev/null 2>&1; then \
			command -v "$$l" 2>/dev/null || echo "$$l"; break; \
		fi; \
	done)
WASM_FEATURES := -mbulk-memory -msimd128 -matomics -mnontrapping-fptoint -msign-ext -mmutable-globals
WASM_SYSROOT_INC := -isystem web/wasm/include
WASM_MODEL_DIR := $(BUILD_DIR)/wasm-model
WASM_MODEL_SRCS := web/bridge.c web/wasm/libc.c $(filter-out src/main.c,$(SRCS))
WASM_MODEL_OBJS := $(patsubst %.c,$(WASM_MODEL_DIR)/%.o,$(WASM_MODEL_SRCS))

$(WASM_MODEL_DIR)/%.o: %.c $(wildcard include/roco_model/*.h) $(wildcard web/wasm/include/*.h)
	@mkdir -p $(@D)
	$(WASM_CC) --target=wasm32 $(WASM_FEATURES) $(WASM_SYSROOT_INC) $(CPPFLAGS) $(CFLAGS) \
		-D_POSIX_C_SOURCE=200809L -DROCO_WEB -c -o $@ $<

$(WEB)/model.wasm: $(WASM_MODEL_OBJS)
	@mkdir -p $(WEB)
	$(WASM_LD) --no-entry --export-memory --initial-memory=67108864 --max-memory=268435456 \
		--gc-sections --strip-debug \
		--wrap=bus_fetch --wrap=bus_read --wrap=bus_write \
		-o $@ $(WASM_MODEL_OBJS)

$(WEB)/model.mjs: web/model.mjs $(WEB)/model.wasm
	@mkdir -p $(WEB)
	cp web/model.mjs $@

$(WEB)/duet.bin: web/duet.S
	mkdir -p $(WEB)
	$(RISCV_AS) -march=rv32ima -mabi=ilp32 -o build/duet.o $<
	riscv64-elf-ld -m elf32lriscv -Ttext=0x10000000 -e 0x10000000 build/duet.o -o build/duet.elf
	$(RISCV_OBJCOPY) -O binary build/duet.elf $@

RTL_SRC := $(filter-out ../rtl/roco_top.sv,$(wildcard ../rtl/*.sv ../rtl/*/*.sv))
web: $(WEB)/rtl.mjs

$(WEB)/topology.json: web/topology.py web/rtl.sv ../sim/sdram_model.sv ../sim/spi_nor_model.sv $(RTL_SRC) $(wildcard ../rtl/*/*.svh)
	mkdir -p $(WEB)
	verilator --json-only --top-module rtl -Wno-fatal -I../rtl/common --Mdir build/tree \
		web/rtl.sv ../sim/sdram_model.sv ../sim/spi_nor_model.sv $(RTL_SRC)
	python3 web/topology.py

WASM_RTL_CXXFLAGS := --target=wasm32 -std=c++20 -O1 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
	$(WASM_FEATURES) -Iweb/wasm/verilated $(WASM_SYSROOT_INC) -Ibuild/rtl

$(WEB)/rtl.wasm: web/rtl.sv web/rtl.cpp web/wasm/libc.c $(wildcard web/wasm/verilated/*) $(wildcard web/wasm/include/*.h) ../sim/sdram_model.sv ../sim/spi_nor_model.sv $(RTL_SRC) $(wildcard ../rtl/*/*.svh)
	@mkdir -p $(WEB) $(BUILD_DIR)/wasm-rtl
	verilator --cc --public-flat-rw --top-module rtl -Wno-fatal -I../rtl/common --Mdir build/rtl \
		web/rtl.sv ../sim/sdram_model.sv ../sim/spi_nor_model.sv $(RTL_SRC)
	$(WASM_CC) --target=wasm32 $(WASM_FEATURES) $(WASM_SYSROOT_INC) -std=c11 -O2 -c \
		-o $(BUILD_DIR)/wasm-rtl/libc.o web/wasm/libc.c
	$(WASM_CXX) $(WASM_RTL_CXXFLAGS) -c -o $(BUILD_DIR)/wasm-rtl/verilated_runtime.o \
		web/wasm/verilated/verilated_runtime.cpp
	$(WASM_CXX) $(WASM_RTL_CXXFLAGS) -c -o $(BUILD_DIR)/wasm-rtl/rtl.o web/rtl.cpp
	@objs="$(BUILD_DIR)/wasm-rtl/libc.o $(BUILD_DIR)/wasm-rtl/verilated_runtime.o $(BUILD_DIR)/wasm-rtl/rtl.o"; \
	for src in build/rtl/Vrtl*.cpp; do \
		obj="$(BUILD_DIR)/wasm-rtl/$$(basename "$$src" .cpp).o"; \
		$(WASM_CXX) $(WASM_RTL_CXXFLAGS) -c -o "$$obj" "$$src" || exit 1; \
		objs="$$objs $$obj"; \
	done; \
	$(WASM_LD) --no-entry --export-memory --initial-memory=134217728 --max-memory=536870912 \
		--gc-sections --strip-debug \
		--export=malloc --export=free --export-if-defined=__wasm_call_ctors \
		-o $@ $$objs

$(WEB)/rtl.mjs: web/rtl.mjs $(WEB)/rtl.wasm
	@mkdir -p $(WEB)
	cp web/rtl.mjs $@

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

-include $(DEPS)

# Assemble tests/asm/hello.S when a RISC-V binutils install is present.
# Otherwise emit the same 44-byte instruction stream directly, so make check
# has no toolchain dependency.
$(HELLO_BIN): tests/asm/hello.S | $(BUILD_DIR)
	@if [ -n "$(RISCV_AS)" ] && [ -n "$(RISCV_OBJCOPY)" ]; then \
		$(RISCV_AS) -march=rv32i -mabi=ilp32 -o $(BUILD_DIR)/hello.o $< && \
		$(RISCV_OBJCOPY) -O binary $(BUILD_DIR)/hello.o $@; \
	else \
		printf '%b' \
			'\267\002\000\200\023\003\200\004\043\240\142\000' \
			'\023\003\220\004\043\240\142\000\023\003\240\000' \
			'\043\240\142\000\267\022\000\200\023\003\020\000' \
			'\043\240\142\000\157\000\000\000' > $@; \
	fi

$(FLASH_TEST): tests/flash_test.c $(MODEL_OBJS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

check: $(BIN) $(HELLO_BIN) $(FLASH_TEST)
	./$(BIN) --bin $(HELLO_BIN) --max-steps 10000
	./$(FLASH_TEST)

clean:
	rm -rf $(BUILD_DIR) $(BIN) $(HELLO_BIN)
