#!/usr/bin/env python3
"""Cold-boot the guest-built kernel in the RTL SoC from a simulated flash slot.

The software SoC compiles and installs the kernel with `install -f`, which
leaves a ROCO packet in a flash slot image. That packet is then replayed into
the Verilator SoC's SPI flash model, so the RTL cold-boot reader, the shared
boot loader, and the guest-built image are checked together.
"""

import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from test_boot import check_order

INSTALL_SCRIPT = (
    "cc -K /src/kernel.i /src/boot.bin /src/boot.sym /tmp/os.bin\n"
    "run mkboot 0 -- /tmp/os.bin /tmp/os.pkt\n"
    "install -f /tmp/os.pkt\n"
    "echo installed\n"
    "exit\n"
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("sim", type=Path, help="Verilator tb_soc_boot with FLASH_ENABLE=1")
    parser.add_argument("image", type=Path)
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="roco-flash-rtl-") as directory:
        slot = Path(directory) / "os.flash"
        install = subprocess.run(
            [str(args.model.resolve()), "--bin", str(args.image.resolve()),
             "--flash", str(slot), "--max-steps", "4000000000"],
            input=INSTALL_SCRIPT, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, check=False, timeout=900,
        )
        try:
            if install.returncode or "roco-model: PASS exit=1" not in install.stdout.splitlines():
                sys.exit("Guest install -f did not complete")
            check_order(install.stdout, (
                "mkboot: completed successfully.\n",
                "roco_os> install -f /tmp/os.pkt\n",
                "Welcome to roco_os.\n",
                "roco_os> echo installed\ninstalled\n",
            ))
            data = slot.read_bytes()
            magic, base, size, crc = struct.unpack_from("<4sIII", data)
            if magic != b"ROCO" or base != 0x10000000 or not 0 < size <= 0x80000:
                sys.exit("Flash slot does not hold a ROCO packet")
            packet = Path(directory) / "os.packet.hex"
            packet.write_text("".join(f"{byte:02x}\n" for byte in data[:16 + size]))
        except SystemExit:
            print(install.stdout, end="")
            raise

        # The SPI reader shifts one byte per 64 core clocks, so a full kernel
        # packet needs tens of millions of cycles before the shell starts.
        boot = subprocess.run(
            [str(args.sim.resolve()), f"+flash={packet}", "+console",
             "+max_cycles=400000000"],
            input="echo cold boot from rtl\nexit\n", stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, check=False, timeout=2400,
        )
        try:
            if boot.returncode or "tb_soc_boot: PASS (0 sdram errors)" not in boot.stdout:
                sys.exit("RTL cold boot did not pass")
            check_order(boot.stdout, (
                "tb_soc_boot: booted flash image\n",
                "Welcome to roco_os.\n",
                "roco_os> echo cold boot from rtl\ncold boot from rtl\n",
                "Bye.\n",
            ))
        except SystemExit:
            print(boot.stdout, end="")
            raise
    print(f"RTL cold boot of the guest-built kernel ({size:,} payload bytes): PASS")


if __name__ == "__main__":
    main()
