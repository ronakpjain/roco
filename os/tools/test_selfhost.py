#!/usr/bin/env python3
"""Boot the self-host image and verify the guest compiler rebuilds itself.

The image built from ``rootfs/selfhost.manifest`` carries three useful
things: a host-cross-compiled ``/bin/cc`` seed, the preprocessed compiler
source at ``/src/cc.i``, and the ordinary shell and job programs.  This test
drives the real UART console:

1. ``cc -B /src/cc.i /tmp/cc1`` builds stage 1 from the seed.
2. ``run /tmp/cc1 0 -- -B /src/cc.i /tmp/cc2`` lets stage 1 build stage 2.
3. Each compiler stage compiles its own small C sample; the samples are
   executed and their fixed output is checked.
4. Stage 1 and stage 2 each compile the same sample.  The resulting images
   are read back over the binary-safe UART console and compared byte for
   byte.  ``--compare-compilers`` extends that check to the two compiler
   images themselves.

No host compilation happens here.  The guest source and compiler are the
real artifacts from the image; only the simulator and the UART transcript
are host-side.

Usage::

    python3 tools/test_selfhost.py build/Vtb_soc_boot \\
        build/roco_os-selfhost.packet.hex

The simulator must be the SoC boot testbench with ``+console`` support.
"""

from __future__ import annotations

import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

# Keep every editor line below the editor's 79-character limit.  Each sample
# stays within its 12-line document so it can be entered through the regular
# UART `edit` command; no sample source is baked into the host test.
SAMPLE_STAGE0 = (
    "int fact(int n)",
    "{",
    "    if (n <= 1) return 1;",
    "    return n * fact(n - 1);",
    "}",
    "int main(void)",
    "{",
    "    if (fact(5) != 120) return 1;",
    '    puts("stage0 sample ok");',
    "    return 0;",
    "}",
)

SAMPLE_STAGE1 = (
    "int main(void)",
    "{",
    "    int s;",
    "    int i;",
    "    s = 0;",
    "    i = 1;",
    "    while (i <= 10) { s = s + i; i = i + 1; }",
    "    if (s != 55) return 1;",
    '    puts("stage1 sample ok");',
    "    return 0;",
    "}",
)

SAMPLE_STAGE2 = (
    "int main(void)",
    "{",
    "    int n;",
    "    n = 3;",
    "    while (n > 0) { putchar('0' + n); n = n - 1; }",
    "    putchar('\\n');",
    '    write(1, "stage2 sample ok\\n", 17);',
    "    return 0;",
    "}",
)

# Unique sentinels separate binary file contents from the shell's next prompt.
EQ1_END = b"__ROCO_SELFHOST_EQ1_6f31__"
EQ2_END = b"__ROCO_SELFHOST_EQ2_6f31__"
CC1_END = b"__ROCO_SELFHOST_CC1_6f31__"
CC2_END = b"__ROCO_SELFHOST_CC2_6f31__"

DEFAULT_EXTRA_CYCLES = 4_000_000_000
MAX_CYCLES = 0xFFFFFFFF


def _editor_file(path: str, lines: tuple[str, ...]) -> str:
    """Return shell input that clears and saves one sample through `edit`."""
    return (
        f"edit {path}\n"
        ".clear\n"
        + "\n".join(lines)
        + "\n.save\n.quit\n"
    )


def _build_commands(compare_compilers: bool) -> bytes:
    """Compose the complete UART script for one self-host run."""
    text = [
        _editor_file("/tmp/s0.c", SAMPLE_STAGE0),
        _editor_file("/tmp/s1.c", SAMPLE_STAGE1),
        _editor_file("/tmp/s2.c", SAMPLE_STAGE2),
        # Seed compiler builds stage 1 in the builder layout.
        "cc -B /src/cc.i /tmp/cc1\n",
        # Stage 1 builds stage 2 from the same preprocessed source.
        "run /tmp/cc1 0 -- -B /src/cc.i /tmp/cc2\n",
        # Each stage compiles and runs its own small program.
        "cc /tmp/s0.c /tmp/s0\n",
        "run /tmp/s0 0\n",
        "run /tmp/cc1 0 -- /tmp/s1.c /tmp/s1\n",
        "run /tmp/s1 0\n",
        "run /tmp/cc2 0 -- /tmp/s2.c /tmp/s2\n",
        "run /tmp/s2 0\n",
        # Both rebuilt compilers compile the same source.  The images are
        # tiny, so reading them back is cheap and proves output equality.
        "run /tmp/cc1 0 -- /tmp/s1.c /tmp/eq1\n",
        "run /tmp/cc2 0 -- /tmp/s1.c /tmp/eq2\n",
        "cat /tmp/eq1\n",
        f"echo {EQ1_END.decode()}\n",
        "cat /tmp/eq2\n",
        f"echo {EQ2_END.decode()}\n",
    ]
    if compare_compilers:
        # Optional but useful: the two compiler images themselves should be
        # identical.  They are read one at a time, never concatenated.
        text.extend((
            "cat /tmp/cc1\n",
            f"echo {CC1_END.decode()}\n",
            "cat /tmp/cc2\n",
            f"echo {CC2_END.decode()}\n",
        ))
    text.append("exit\n")
    return "".join(text).encode("ascii")


def _fail(message: str, transcript: bytes | None = None) -> None:
    """Print a bounded diagnostic transcript and exit nonzero."""
    if transcript:
        preview = transcript[-20000:]
        sys.stderr.buffer.write(preview)
        if len(transcript) > len(preview):
            sys.stderr.write("\n... transcript truncated ...\n")
    sys.exit(message)


def _between(data: bytes, start: bytes, end: bytes, label: str,
             transcript: bytes) -> bytes:
    """Return the bytes between one exact marker pair."""
    offset = data.find(start)
    if offset < 0:
        _fail(f"Missing UART marker for {label}: {start!r}", transcript)
    rest = data[offset + len(start):]
    stop = rest.find(end)
    if stop < 0:
        _fail(f"Missing end marker for {label}: {end!r}", transcript)
    return rest[:stop]


def _require_order(data: bytes, markers: tuple[bytes, ...], transcript: bytes) -> None:
    """Require every marker once, in causal order."""
    offset = 0
    for marker in markers:
        position = data.find(marker, offset)
        if position < 0:
            _fail(f"Missing or out-of-order UART output: {marker!r}", transcript)
        offset = position + len(marker)


def _digest(data: bytes) -> str:
    """Return a short sha256 prefix for the PASS report."""
    return hashlib.sha256(data).hexdigest()[:16]


def main(argv: list[str] | None = None) -> int:
    """Run the self-host image and validate compiler stages and samples."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("sim", type=Path, help="Vtb_soc_boot simulator")
    parser.add_argument("packet", type=Path, help="selfhost boot packet hex")
    parser.add_argument(
        "--max-cycles", type=int, default=DEFAULT_EXTRA_CYCLES,
        help="extra simulator cycles beyond packet loading "
             f"(default: {DEFAULT_EXTRA_CYCLES})")
    parser.add_argument(
        "--compare-compilers", action="store_true",
        help="also read back /tmp/cc1 and /tmp/cc2 over UART and compare them")
    parser.add_argument(
        "--dump-dir", type=Path,
        help="write the captured sample/compiler images here for inspection")
    parser.add_argument(
        "--timeout", type=int, default=3600,
        help="host wall-clock timeout in seconds (default: 3600)")
    args = parser.parse_args(argv)

    sim = args.sim.resolve()
    packet = args.packet.resolve()
    if not sim.is_file():
        sys.exit(f"Simulator not found: {sim}")
    if not packet.is_file():
        sys.exit(f"Packet not found: {packet}")

    # Match tools/test_boot.py: packet loading scales with the number of
    # 16-byte boot records, then the console workload gets its own budget.
    cycles = 160 * len(packet.read_bytes().splitlines()) + args.max_cycles
    cycles = min(cycles, MAX_CYCLES)
    command = [
        str(sim), f"+packet={packet}", "+console",
        f"+max_cycles={cycles}",
    ]
    commands = _build_commands(args.compare_compilers)
    try:
        run = subprocess.run(
            command, input=commands, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        sys.exit(f"Self-host simulation exceeded the {args.timeout}s host timeout")
    output = run.stdout

    if run.returncode or b"tb_soc_boot: PASS (0 sdram errors)" not in output:
        _fail("Self-host simulation failed", output)

    # Text-side checks happen first so a compile error is reported before the
    # binary capture markers below are interpreted.
    _require_order(output, (
        b"stage0 sample ok\n",
        b"stage1 sample ok\n",
        b"321\nstage2 sample ok\n",
    ), output)
    _require_order(output, (
        b"/tmp/cc1: completed successfully.\n",
        b"/tmp/s0: completed successfully.\n",
        b"/tmp/s1: completed successfully.\n",
        b"/tmp/s2: completed successfully.\n",
    ), output)
    if b"cc:" in output.split(b"roco_os> cat /tmp/eq1\n", 1)[0]:
        _fail("Guest compiler reported a diagnostic", output)

    eq1 = _between(
        output, b"roco_os> cat /tmp/eq1\n",
        b"roco_os> echo " + EQ1_END + b"\n", "stage1 sample image", output)
    eq2 = _between(
        output, b"roco_os> cat /tmp/eq2\n",
        b"roco_os> echo " + EQ2_END + b"\n", "stage2 sample image", output)
    if eq1 != eq2:
        differing = next(
            (index for index, pair in enumerate(zip(eq1, eq2))
             if pair[0] != pair[1]),
            min(len(eq1), len(eq2)))
        _fail(
            f"Stage 1 and stage 2 sample images differ at offset {differing:#x} "
            f"({len(eq1)} vs {len(eq2)} bytes)", output)
    if len(eq1) < 16 or eq1[:4] != b"ROCO":
        _fail("The rebuilt compilers did not produce a roco image", output)

    compiler1 = compiler2 = None
    if args.compare_compilers:
        compiler1 = _between(
            output, b"roco_os> cat /tmp/cc1\n",
            b"roco_os> echo " + CC1_END + b"\n", "stage1 compiler", output)
        compiler2 = _between(
            output, b"roco_os> cat /tmp/cc2\n",
            b"roco_os> echo " + CC2_END + b"\n", "stage2 compiler", output)
        if (len(compiler1) < 16 or compiler1[:4] != b"ROCO"
                or len(compiler2) < 16 or compiler2[:4] != b"ROCO"):
            _fail("A rebuilt compiler image is not a roco image", output)
        if compiler1 != compiler2:
            differing = next(
                (index for index, pair in enumerate(zip(compiler1, compiler2))
                 if pair[0] != pair[1]),
                min(len(compiler1), len(compiler2)))
            _fail(
                f"Stage 1 and stage 2 compilers differ at offset {differing:#x} "
                f"({len(compiler1)} vs {len(compiler2)} bytes)", output)

    if args.dump_dir:
        dump = args.dump_dir.resolve()
        dump.mkdir(parents=True, exist_ok=True)
        (dump / "eq1.bin").write_bytes(eq1)
        (dump / "eq2.bin").write_bytes(eq2)
        if compiler1 is not None:
            (dump / "cc1.bin").write_bytes(compiler1)
            (dump / "cc2.bin").write_bytes(compiler2)

    detail = (
        f"sample {len(eq1)} bytes sha256:{_digest(eq1)}")
    if compiler1 is not None:
        detail += (
            f", compiler {len(compiler1)} bytes "
            f"sha256:{_digest(compiler1)}")
    print(f"Self-host: PASS ({detail})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
