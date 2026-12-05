#!/usr/bin/env python3
"""Run the SoC UART boot testbench and check both programs' serial output."""

import argparse
import subprocess
import sys
from pathlib import Path


def main():
    """Run one boot image and validate its UART transcript.

    Default mode checks the hello/worker image. --probe expects the isolation
    fault report. --console feeds a command script to the shell and checks
    the causal order of the resulting output lines.

    Raises:
        SystemExit: The simulation or one of the expected transcript checks
            failed.
    """
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sim", type=Path)
    parser.add_argument("image", type=Path, help="packet hex, or a flat binary with --model")
    parser.add_argument("--model", action="store_true", help="run in the functional SoC model")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--probe", action="store_true")
    modes.add_argument("--console", action="store_true")
    modes.add_argument("--workbench", action="store_true")
    args = parser.parse_args()
    sim, image = args.sim.resolve(), args.image.resolve()
    budget = 400_000_000 if args.console or args.workbench else 30_000_000
    if args.model:
        command = [str(sim), "--bin", str(image), "--max-steps", str(budget)]
        passed = "roco-model: PASS exit=1"
        probe_fault = "roco-model: FAIL exit=1293"
    else:
        # The packet has one byte per line; allow 160 clocks per byte.
        cycles = 160 * len(image.read_bytes().splitlines()) + budget
        command = [str(sim), f"+packet={image}", f"+max_cycles={cycles}"]
        if args.console or args.workbench:
            command.append("+console")
        passed = "tb_soc_boot: PASS (0 sdram errors)"
        probe_fault = "tb_soc_boot: FAIL code=1293 (0 sdram errors)"
    commands = None
    if args.console:
        # Feed shell commands over the same UART the host would use. The
        # transcript exercise covers every command module and the editor.
        commands = (
            "help\r\necho UART input\nmissing\n" + "x" * 80 + "\n"
            "ls /\ncat /readme.txt\npwd\ncd /home/user\npwd\ncd /\npwd\n"
            "mkdir /tmp/work\nls /tmp\nrmdir /tmp/work\nls /tmp\n"
            "edit /tmp/note.txt\nhello file\n.list\n.save\n.quit\n"
            "cat /tmp/note.txt\n"
            "mv /tmp/note.txt /tmp/renamed.txt\ncat /tmp/renamed.txt\n"
            "rm /tmp/renamed.txt\ncat /tmp/renamed.txt\ndf\n"
            "jobs\nrun missing &\nrun worker now\nrun countdown &\nrun countdown &\nrun worker &\nhart\njobs\nwait\n"
            "run countdown 0 &\necho shell still active\nrun worker 0 &\nwait\n"
            "run /bin/primes &\nwait\ncat /tmp/primes.txt\n"
            "run chain &\nwait\ncat /tmp/chained.txt\njobs\n"
            "run spin &\nps\nkill 2\njobs\nwait\n"
            "run alloc &\nwait\ncat /tmp/alloc.ok\n"
            "sleep 200000\nuptime\n"
            "echo recall me\n\x1b[A\n"
            "echo second\n\x1bOA\n"
            "run countdown\n"
            "run worker 0\n"
            "edit /home/user/notes.txt\n.list\nappended line\n.save\n.quit\ncat /home/user/notes.txt\n"
            "edit\n.clear\nprint temporary\nset 40\nadd 2\nshow\nrepeat 2 hi\n"
            ".set 1 print script works\n.list\n.quit\nscript\n"
            "edit\n.del 5\ninvalid\n.quit\nscript\nexit\n"
        )
    if args.workbench:
        commands = (
            "cd /tmp\nvi 'modal note'\n"
            "ialpha beta\ngamma\njunk\x1bgg0dw"
            "uu\x12\x12Gdd"
            "/gamma\nVyp"
            ":q\n:wq\n"
            "cat modal note\n"
            "vi 'modal note'\n"
            ":1\ncwchanged\x1bu:%s/gamma/changed/g\n:q!\n"
            "cat modal note\n"
            "vi demo.c\n"
            "iint sum(int n) { if (n == 0) return 0; return n + sum(n - 1); }\n"
            'int main(void) { if (sum(6) != 21) return 1; puts("native RV32"); return 0; }\n'
            "\x1b:wq\n"
            "cc demo.c app\n"
            "run ./app 0\n"
            "vi demo.c\n:%s/native RV32/rebuilt RV32/\n:wq\n"
            "cc demo.c app\n"
            "run ./app 0\n"
            "vi bad.c\niint main( {\x1b:wq\n"
            "cc bad.c app\n"
            "run ./app\n"
            "exit\n\x04\x04"
        )
    run = subprocess.run(
        command,
        input=commands,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    if args.probe:
        # Supervisor trap marker (0x400), hart 1 (0x100), load page fault (13).
        if not run.returncode or probe_fault not in run.stdout:
            print(run.stdout, end="")
            sys.exit("Expected a supervisor load-page-fault report from hart 1")
        # The crash report names the process, decodes the cause, and resolves
        # the faulting pc through the program's linked symbol table.
        for line in (
            "*** roco_os panic: user-mode fault on hart 1, pid 2 (/bin/probe)",
            "cause 13 (load page fault)  epc ",
            "    user stack ",
            " main+0x",
        ):
            if line not in run.stdout:
                print(run.stdout, end="")
                sys.exit(f"Missing crash report detail: {line!r}")
        print("User isolation: PASS (hart 1 supervisor load page fault)")
        return
    if run.returncode or passed not in run.stdout.splitlines():
        print(run.stdout, end="")
        sys.exit("SoC boot test failed")
    if args.workbench:
        expected = (
            "\x1b[?1049h", "Unsaved changes", "\x1b[?1049l",
            "roco_os> cat modal note\nbeta\ngamma\ngamma\nroco_os> ",
            "\x1b[?1049h", "Substitution complete", "\x1b[?1049l",
            "roco_os> cat modal note\nbeta\ngamma\ngamma\nroco_os> ",
            "cc demo.c app\n",
            "run ./app 0\nnative RV32\n./app: completed successfully.\n",
            "cc demo.c app\n",
            "run ./app 0\nrebuilt RV32\n./app: completed successfully.\n",
            "cc bad.c app\ncc:",
            "run ./app\nrebuilt RV32\n./app: completed successfully.\n",
            "Bye.\n",
        )
        try:
            check_order(run.stdout, expected)
        except SystemExit:
            print(run.stdout, end="")
            raise
        print("Guest editor and native compiler: PASS")
        return
    print(run.stdout, end="")
    if args.console:
        transcript = run.stdout.replace("\x1b[K", "")
        expected = (
            "Welcome to roco_os.\n"
            "Type help for commands, ls to browse the RAM filesystem.\n"
            "roco_os user shell; type help.\n"
            "roco_os> help\n"
            "Commands: help, hart, echo, ls, cat, pwd, cd, mkdir, rmdir, mv, rm, df, run, jobs, ps, kill, sleep, uptime, wait, vi, cc, edit, script, install, exit\n"
            "run PROGRAM [0|1] [-- ARGS...] [&]; vi [FILE]; cc SOURCE OUTPUT\n"
            "roco_os> echo UART input\nUART input\n"
            "roco_os> missing\nUnknown command; try help.\n"
            "roco_os> " + "x" * 79 + "\nLine too long.\n"
        )
        if expected not in transcript:
            sys.exit("Unexpected shell transcript")
        # UART lines can arrive from either hart; check the causal order,
        # not their exact position relative to the next shell prompt.
        # Background jobs are not allowed to write to the console, so only
        # the shell's own output appears in the transcript.
        check_order(transcript, (
            "d bin\nd dev\nd examples\nd home\n- motd\n- readme.txt\nd tmp\n",
            "This is a small RV32",
            "roco_os> pwd\n/\nroco_os> ",
            "roco_os> pwd\n/home/user\nroco_os> ",
            "roco_os> pwd\n/\nroco_os> ",
            "d work\nroco_os> ",
            "Editing /tmp/note.txt.\n",
            "1 hello file\n",
            "Saved /tmp/note.txt.\n",
            "hello file\nroco_os> ",
            "hello file\nroco_os> ",
            "cat: cannot open /tmp/renamed.txt.\n",
            "blocks ",
            "Started on hart 1.\n", "That program is already active.\n", "Started on hart 1.\n",
            "hart 0\n",
            "worker: completed successfully.\n", "countdown: completed successfully.\n",
            "Started on hart 0.\n", "shell still active\n",
            "worker: completed successfully.\n", "countdown: completed successfully.\n",
            "Started on hart 1.\n",
            "2\n3\n5\n7\n11\n",
            "97\nroco_os> ",
            "Started on hart 1.\n",
            "chained\nroco_os> ",
            "chain: completed successfully.\n",
            "Started on hart 1.\n",
            "pid 1 shell: active on hart 0.\n",
            "pid 2 spin: active on hart 1.\n",
            "countdown: completed successfully.\n",
            "Started on hart 1.\n",
            "alloc ok\nroco_os> ",
            "ticks ",
            "recall me\n",
            "recall me\n",
            "second\n",
            "second\n",
            "countdown: 3\n",
            "countdown: done\n",
            "countdown: completed successfully.\n",
            "hart 0 user worker\n",
            "worker: completed successfully.\n",
            "appended line\n",
            "1 print script works\n2 set 40\n3 add 2\n4 show\n5 repeat 2 hi\n",
            "script works\n42\nhi\nhi\n", "script works\n42\nScript error on line 5.\n",
            "Bye.\n",
        ))
        if run.stdout.count("Started on hart 0.\n") != 2:
            sys.exit("Expected two foreground-style launches on hart 0")
        return
    for expected in ("hart 0 user hello\n", "hart 1 user worker\n"):
        if run.stdout.count(expected) != 1:
            sys.exit(f"Expected exactly one UART message: {expected.rstrip()!r}")


def check_order(transcript, expected):
    """Require one occurrence of each marker in causal order."""
    offset = 0
    for marker in expected:
        pos = transcript.find(marker, offset)
        if pos < 0:
            sys.exit(f"Missing or out-of-order shell output: {marker.rstrip()!r}")
        offset = pos + len(marker)


if __name__ == "__main__":
    main()
