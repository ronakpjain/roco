#!/usr/bin/env python3
"""Preprocess the native compiler and runtime as one guest translation unit."""

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path


SOURCE_DIR = Path(__file__).resolve().parents[1] / "user"
UNITS = ("cc.c", "native_cc.c", "native_emit.c", "lib.c")
HEADERS = ("native_cc.h", "native_emit.h", "syscall.h", "lib.h")
# lib.c functions excluded from the bootstrap unit. Only the runtime pieces
# the compiler itself calls are kept (strlen, strcmp, strcpy, strcat,
# malloc, free, make_temp_dir); the rest would bloat the guest compile and
# its output. Keep this in sync with the LIB_BOOTSTRAP_MINIMAL guards.
BOOTSTRAP_DEFINE = "#define LIB_BOOTSTRAP_MINIMAL 1"
MAX_SOURCE_BYTES = 120 * 1024


def compact_source(preprocessed):
    """Remove blank lines and leading whitespace from preprocessed C."""
    lines = [line.strip() for line in preprocessed.split(b"\n")]
    source = b"\n".join(line for line in lines if line) + b"\n"
    if not any(lines) or b"\0" in source or any(line.startswith(b"#") for line in lines):
        raise ValueError("expected a nonempty preprocessed C translation unit")
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", type=Path, required=True, help="host roco_cc executable")
    parser.add_argument("-o", "--output", type=Path, required=True, help="preprocessed source file")
    args = parser.parse_args()
    output = args.output.resolve()

    try:
        with tempfile.TemporaryDirectory(prefix=".bootstrap-", dir=output.parent) as scratch:
            directory = Path(scratch)
            for name in (*UNITS, *HEADERS):
                (directory / name).write_bytes((SOURCE_DIR / name).read_bytes())
            amalgam = directory / "compiler.c"
            amalgam.write_text(
                BOOTSTRAP_DEFINE + "\n"
                + "".join(f'#include "{name}"\n' for name in UNITS),
                encoding="utf-8",
            )
            preprocessed = directory / "compiler.i"
            subprocess.run(
                [str(args.cc.resolve()), "-E", "-o", str(preprocessed), str(amalgam)],
                check=True,
            )
            source = compact_source(preprocessed.read_bytes())
            if len(source) > MAX_SOURCE_BYTES:
                sys.exit(f"mkbootstrap: {len(source)} source bytes exceed the 120 KiB limit")
            preprocessed.write_bytes(source)
            preprocessed.replace(output)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"mkbootstrap: {error}")
    print(f"mkbootstrap: wrote {output} ({len(source)} bytes)")


if __name__ == "__main__":
    main()
