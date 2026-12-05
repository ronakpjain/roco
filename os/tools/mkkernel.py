#!/usr/bin/env python3
"""Prepare the C translation unit and boot platform for the guest kernel build."""

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

from mkbootstrap import MAX_SOURCE_BYTES, compact_source

ROOT = Path(__file__).resolve().parents[1]
UNITS = ("kernel.c", "fs.c", "kernel_install.c", "kernel_flash.c")
BASE = 0x10000000
TEXT_BASE = 0x10010000
IMPORTS = (
    "clear_tick", "crash_kernel_sym_addrs", "crash_kernel_sym_count",
    "crash_kernel_sym_names", "crash_kernel_text", "crash_program_count",
    "crash_program_paths", "crash_program_sym_addrs", "crash_program_sym_count",
    "crash_program_sym_names", "crash_program_text_end", "crash_program_text_start",
    "crash_stack_tops", "enable_paging", "enter_user", "flush_icache",
    "install_trampoline_end", "install_trampoline_start", "page_tables",
    "read_stval", "restart_worker", "resume_worker", "rootfs_count",
    "rootfs_data", "rootfs_entries", "rootfs_names", "set_scratch", "spin_lock",
    "spin_unlock",
)


def preprocess(cc, output):
    """Amalgamate the real kernel sources before invoking the host preprocessor."""
    with tempfile.TemporaryDirectory(prefix=".kernel-", dir=output.parent) as scratch:
        source = Path(scratch) / "kernel.c"
        source.write_text("".join(f'#include "{ROOT / unit}"\n' for unit in UNITS))
        expanded = source.with_suffix(".i")
        subprocess.run([str(cc.resolve()), "-E", "-o", str(expanded), str(source)], check=True)
        text = compact_source(expanded.read_bytes())
        if not text.strip() or len(text) > MAX_SOURCE_BYTES:
            raise ValueError(f"invalid kernel source size ({len(text)} bytes)")
        expanded.write_bytes(text)
        expanded.replace(output)


def platform(binary, linker_map, output, imports):
    """Pad the linked assembly and rootfs to the guest compiler's text base."""
    addresses = {}
    for line in linker_map.read_text().splitlines():
        fields = line.split()
        if len(fields) == 2 and fields[0].startswith("0x"):
            addresses[fields[1]] = int(fields[0], 16)
    data = binary.read_bytes()
    if (addresses.get("_start") != BASE or not data or
            len(data) > TEXT_BASE - BASE or
            not BASE < addresses.get("_end", 0) <= TEXT_BASE):
        raise ValueError("assembly, rootfs, and BSS must fit below the kernel text base")
    for name in IMPORTS:
        if not BASE <= addresses.get(name, 0) < TEXT_BASE:
            raise ValueError(f"missing or out-of-range platform symbol: {name}")
    output.write_bytes(data.ljust(TEXT_BASE - BASE, b"\0"))
    imports.write_text("".join(f"{name} {addresses[name]:08x}\n" for name in IMPORTS))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    source = commands.add_parser("source")
    source.add_argument("--cc", type=Path, required=True)
    source.add_argument("output", type=Path)
    boot = commands.add_parser("platform")
    boot.add_argument("binary", type=Path)
    boot.add_argument("map", type=Path)
    boot.add_argument("output", type=Path)
    boot.add_argument("imports", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "source":
            preprocess(args.cc, args.output)
        else:
            platform(args.binary, args.map, args.output, args.imports)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"mkkernel: {error}")


if __name__ == "__main__":
    main()
