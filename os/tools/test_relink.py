#!/usr/bin/env python3
"""Extract a kernel linked by the guest and compare it with the host link."""

import argparse
import subprocess
import sys
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sim", type=Path)
    parser.add_argument("packet", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    reference = args.reference.read_bytes()
    guest_path = b"/tmp/roco_os.bin"
    extract = b"roco_os> cat " + guest_path + b"\n"
    commands = (
        b"run ldkernel 0 -- /examples/kernel.rlk " + guest_path + b"\n"
        b"cat " + guest_path + b"\nexit\n"
    )
    run = subprocess.run(
        [str(args.sim.resolve()), f"+packet={args.packet.resolve()}",
         "+console", "+max_cycles=400000000"],
        input=commands,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    prefix, found, remaining = run.stdout.partition(extract)
    image = remaining[:len(reference)]
    tail = remaining[len(reference):]
    if (run.returncode or not found
            or b"ldkernel: completed successfully.\n" not in prefix
            or not tail.startswith(b"roco_os> exit\n")
            or b"tb_soc_boot: PASS (0 sdram errors)" not in tail):
        sys.stderr.buffer.write(prefix + found + remaining[:512] + b"\n" + tail[-512:])
        sys.exit("Guest did not produce and export the complete kernel image")
    if image != reference:
        diff = next(i for i, pair in enumerate(zip(image, reference)) if pair[0] != pair[1])
        sys.exit(f"Guest output differs from the host kernel at offset {diff:#x}")
    args.output.write_bytes(image)
    print(f"Guest kernel link: PASS ({len(image)} bytes match the host link)")


if __name__ == "__main__":
    main()
