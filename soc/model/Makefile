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

SRCS := $(wildcard src/*.c)
OBJS := $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

RISCV_AS ?= $(shell command -v riscv64-elf-as 2>/dev/null)
RISCV_OBJCOPY ?= $(shell command -v riscv64-elf-objcopy 2>/dev/null)

.PHONY: all check clean

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

-include $(DEPS)

# Assemble the milestone-1 image when a RISC-V binutils install is present.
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

check: $(BIN) $(HELLO_BIN)
	./$(BIN) --bin $(HELLO_BIN) --max-steps 10000

clean:
	rm -rf $(BUILD_DIR) $(BIN) $(HELLO_BIN)
