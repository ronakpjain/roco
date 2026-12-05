#!/usr/bin/env python3
"""Boot the self-host image and verify the guest compiler rebuilds itself.

The image built from ``rootfs/selfhost.manifest`` carries a
host-cross-compiled ``/bin/cc`` seed, the preprocessed compiler source at
``/src/cc.i``, a ``/bin/hash`` digest tool, and the ordinary shell and job
programs.  This test drives the real UART console:

1. ``cc -B /src/cc.i /tmp/cc1`` builds stage 1 from the seed.
2. ``run /tmp/cc1 0 -- -B /src/cc.i /tmp/cc2`` lets stage 1 build stage 2.
3. Each compiler stage compiles its own small C sample; the samples are
   executed and their fixed output is checked.
4. Stage 1 and stage 2 each compile the same sample; the FNV-1a digests
   reported by ``/bin/hash`` must match.
   ``--compare-compilers`` extends that check to the two compiler images
   themselves.  Only short digests cross the UART, never whole binaries.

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
import re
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

# Matches one `/bin/hash` report line: `hash <8 hex> <size>`.
_HASH_RE = re.compile(rb"hash ([0-9a-f]{8}) ([0-9]+)")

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


def _hash_run(path: str) -> str:
    """Return the shell line that hashes one guest file with /bin/hash."""
    return f"run /bin/hash 0 -- {path}\n"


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
        # Both rebuilt compilers compile the same source; the digests of
        # their outputs must match.
        "run /tmp/cc1 0 -- /tmp/s1.c /tmp/eq1\n",
        "run /tmp/cc2 0 -- /tmp/s1.c /tmp/eq2\n",
        _hash_run("/tmp/eq1"),
        _hash_run("/tmp/eq2"),
    ]
    if compare_compilers:
        # The stage-1 and stage-2 compiler images themselves must match.
        # Only short digests cross the UART, never the full binaries.
        text.extend((
            _hash_run("/tmp/cc1"),
            _hash_run("/tmp/cc2"),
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


def _hash_after(data: bytes, command: bytes, label: str) -> tuple[str, int]:
    """Return the (hex, size) digest the guest reports after a command.

    The transcript echoes the typed command, so the first `hash ...` line
    following that echo belongs to this invocation.
    """
    offset = data.find(command)
    if offset < 0:
        _fail(f"Missing UART marker for {label}: {command!r}", data)
    match = _HASH_RE.search(data, offset + len(command))
    if match is None:
        _fail(f"Missing hash report for {label}", data)
    return match.group(1).decode(), int(match.group(2))


def _require_order(data: bytes, markers: tuple[bytes, ...], transcript: bytes) -> None:
    """Require every marker once, in causal order."""
    offset = 0
    for marker in markers:
        position = data.find(marker, offset)
        if position < 0:
            _fail(f"Missing or out-of-order UART output: {marker!r}", transcript)
        offset = position + len(marker)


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
        help="also hash /tmp/cc1 and /tmp/cc2 over UART and compare digests")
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
    if b"cc:" in output.split(b"roco_os> run /bin/hash", 1)[0]:
        _fail("Guest compiler reported a diagnostic", output)

    # Only short digests cross the UART now; compare the hex strings and
    # sizes instead of transferring whole binaries.
    eq1 = _hash_after(output, b"run /bin/hash 0 -- /tmp/eq1\n",
                      "stage1 sample image")
    eq2 = _hash_after(output, b"run /bin/hash 0 -- /tmp/eq2\n",
                      "stage2 sample image")
    if eq1 != eq2:
        _fail(f"Stage 1 and stage 2 sample images differ: {eq1} vs {eq2}",
              output)
    if eq1[1] < 16:
        _fail("The rebuilt compilers did not produce a roco image", output)

    compiler = None
    if args.compare_compilers:
        compiler = _hash_after(output, b"run /bin/hash 0 -- /tmp/cc1\n",
                               "stage1 compiler")
        compiler2 = _hash_after(output, b"run /bin/hash 0 -- /tmp/cc2\n",
                                "stage2 compiler")
        if compiler != compiler2:
            _fail(f"Stage 1 and stage 2 compilers differ: "
                  f"{compiler} vs {compiler2}", output)
        if compiler[1] < 16:
            _fail("A rebuilt compiler image is not a roco image", output)

    detail = f"sample {eq1[1]} bytes hash:{eq1[0]}"
    if compiler is not None:
        detail += f", compiler {compiler[1]} bytes hash:{compiler[0]}"
    print(f"Self-host: PASS ({detail})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
