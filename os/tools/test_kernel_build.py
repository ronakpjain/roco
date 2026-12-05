#!/usr/bin/env python3
"""Compile, package, and boot the kernel from the Roco console."""

import argparse
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

from test_boot import check_order


def check_console(command, script, expected):
    run = subprocess.run(
        [*command, "--max-steps", "4000000000"],
        input=script, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, check=False, timeout=180,
    )
    try:
        if run.returncode or "roco-model: PASS exit=1" not in run.stdout.splitlines():
            sys.exit("Guest kernel did not boot and exit successfully")
        check_order(run.stdout, expected)
    except SystemExit:
        print(run.stdout, end="")
        raise


def check_install(command, install, without_flash=False):
    compile_kernel = "cc -K /src/kernel.i /src/boot.bin /src/boot.sym /tmp/os.bin"
    # Without a flash device the persistent install must fail and leave the
    # running kernel alone, so the SDRAM install still works afterwards.
    probe = "install -f /tmp/os.pkt\n" if without_flash else ""
    probe_expected = (
        ("roco_os> install -f /tmp/os.pkt\ninstall: failed (-8).\n",)
        if without_flash else ()
    )
    check_console(command, (
        "install /src/boot.bin\n"
        f"{compile_kernel}\n"
        "run mkboot 0 -- /tmp/os.bin /tmp/os.pkt\n"
        + probe +
        f"{install}\n"
        "echo booted guest-built kernel\n"
        "run worker 1\n"
        "exit\n"
    ), (
        "roco_os> install /src/boot.bin\ninstall: failed",
        f"roco_os> {compile_kernel}\n",
        "mkboot: completed successfully.\n",
        *probe_expected,
        f"roco_os> {install}\n",
        "Welcome to roco_os.\n",
        "roco_os> echo booted guest-built kernel\nbooted guest-built kernel\n",
        "worker: completed successfully.\n",
        "Bye.\n",
    ))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("image", type=Path)
    parser.add_argument("--persistent", action="store_true")
    args = parser.parse_args()

    model = str(args.model.resolve())
    seed = [model, "--bin", str(args.image.resolve())]
    if not args.persistent:
        check_install(seed, "install /tmp/os.pkt", without_flash=True)
        print("Guest kernel compilation and warm install: PASS")
        return

    with tempfile.TemporaryDirectory(prefix="roco-flash-") as directory:
        slot = Path(directory) / "os.flash"
        check_install([*seed, "--flash", str(slot)], "install -f /tmp/os.pkt")
        data = slot.read_bytes()
        magic, base, size, crc = struct.unpack_from("<4sIII", data)
        if (len(data) != 0x100000 or magic != b"ROCO" or base != 0x10000000
                or not 0 < size <= 0x80000 or zlib.crc32(data[16:16 + size]) != crc):
            sys.exit("Flash backing does not contain a complete ROCO packet")
        check_console([model, "--flash", str(slot)], "echo cold boot\nexit\n", (
            "Welcome to roco_os.\n",
            "roco_os> echo cold boot\ncold boot\n",
            "Bye.\n",
        ))
    print(f"Guest kernel persistent install and cold boot ({size:,} payload bytes): PASS")


if __name__ == "__main__":
    main()
