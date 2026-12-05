#!/bin/sh
# Assemble, link, and run the directed model tests.
#
# Every test writes 1 to tohost on success and a diagnostic code otherwise.
# The runner treats "PASS exit=1" as success and anything else as failure.

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd)
model=${ROCO_MODEL:-"$root/roco-model"}
asm=${RISCV_AS:-riscv64-elf-as}
ld=${RISCV_LD:-riscv64-elf-ld}
objcopy=${RISCV_OBJCOPY:-riscv64-elf-objcopy}
linker="$here/asm/link.ld"

if [ ! -x "$model" ]; then
  echo "missing model binary: $model (run make first)" >&2
  exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/roco-model-tests.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

default_tests="counter_enable csr_intent ecall_deleg hello interrupt_deleg \
interrupt_priority page_fault trap_causes vectored warm_boot xret"
tests=${*:-$default_tests}

passed=0
failed=0
summary=""

for name in $tests; do
  src="$here/asm/$name.S"
  if [ ! -f "$src" ]; then
    echo "FAIL  $name (missing $src)"
    failed=$((failed + 1))
    summary="$summary $name"
    continue
  fi
  "$asm" -march=rv32i_zicsr -mabi=ilp32 -o "$tmp/$name.o" "$src"
  "$ld" -m elf32lriscv -T "$linker" -o "$tmp/$name.elf" "$tmp/$name.o"
  "$objcopy" -O binary "$tmp/$name.elf" "$tmp/$name.bin"

  status=0
  output=$("$model" --bin "$tmp/$name.bin" --max-steps 200000 2>&1 >/dev/null) || status=$?

  if [ "$status" -eq 0 ] && printf '%s\n' "$output" | grep -q 'PASS exit=1'; then
    echo "PASS  $name"
    passed=$((passed + 1))
  else
    echo "FAIL  $name"
    printf '%s\n' "$output" | tail -n 1
    failed=$((failed + 1))
    summary="$summary $name"
  fi
done

echo
echo "$passed passed, $failed failed"
if [ "$failed" -ne 0 ]; then
  echo "failed:$summary"
  exit 1
fi
