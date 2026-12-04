#!/usr/bin/env python3
"""Run the SoC console simulator with a raw host terminal.

The UART forwards bytes, not lines.  On a terminal this wrapper disables
canonical input, echo, and keyboard signal generation so Escape and control
bytes reach the guest immediately.  Output processing is untouched, so
newlines still display normally.  Piped stdin is exec'd straight through, so
scripts and the boot testbench keep the simulator's original input stream.

The original termios settings are restored on normal exit, on termination
signals, and on errors.  Signals are handled before raw mode is entered.

Usage: console.py <simulator> [simulator arguments ...]
"""

import argparse
import os
import signal
import subprocess
import sys
import termios


def _flag(name):
    """Return an optional termios flag, or zero when the host lacks it."""
    return getattr(termios, name, 0)


# Disable input editing and host flow/signal handling.  Clearing ICRNL/INLCR
# keeps CR and LF distinct, and disabling ISIG makes Ctrl-C, Ctrl-Z, and
# Ctrl-\ ordinary bytes.  Output flags are deliberately left as they were.
_INPUT_CLEAR = (
    termios.BRKINT | termios.ICRNL | termios.INLCR | termios.IGNCR
    | termios.INPCK | termios.ISTRIP | termios.IXON | termios.IXOFF
    | termios.PARMRK | _flag("IXANY") | _flag("IMAXBEL")
)
_LOCAL_CLEAR = (
    termios.ECHO | termios.ECHOE | termios.ECHOK | termios.ECHONL
    | termios.ICANON | termios.IEXTEN | termios.ISIG
    | _flag("ECHOCTL") | _flag("ECHOKE")
)


class RawTerminal:
    """Byte-at-a-time input on one terminal, restored exactly once."""

    def __init__(self, fd):
        self.fd = fd
        self.saved = None

    def enter(self):
        """Save the current settings, publish them, then switch to raw input."""
        saved = termios.tcgetattr(self.fd)
        raw = list(saved)
        raw[6] = list(saved[6])
        raw[0] &= ~_INPUT_CLEAR
        raw[2] = (raw[2] & ~(termios.CSIZE | termios.PARENB)) | termios.CS8
        raw[3] &= ~_LOCAL_CLEAR
        raw[6][termios.VMIN] = 1
        raw[6][termios.VTIME] = 0
        # Publish before changing modes so a signal handler can always undo it.
        self.saved = saved
        termios.tcsetattr(self.fd, termios.TCSANOW, raw)

    def restore(self):
        """Restore the saved settings; safe to call repeatedly or re-entrantly."""
        saved = self.saved
        if saved is None:
            return
        try:
            # TCSANOW avoids waiting for queued output to drain.  The flush
            # drops unread bytes and clears BSD's transient PENDIN bit.
            termios.tcsetattr(self.fd, termios.TCSANOW, saved)
            termios.tcflush(self.fd, termios.TCIFLUSH)
        except termios.error:
            pass
        finally:
            self.saved = None


def main(argv=None):
    """Run the simulator under raw input, or exec it for non-terminal stdin."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("sim", help="path to the Vtb_soc_boot simulator")
    parser.add_argument(
        "sim_args", nargs=argparse.REMAINDER,
        help="simulator arguments, such as +packet=... +console",
    )
    args = parser.parse_args(argv)
    command = [args.sim, *args.sim_args]

    # Pipe mode: no wrapper process and no termios calls.
    if not sys.stdin.isatty():
        os.execvp(args.sim, command)

    terminal = RawTerminal(sys.stdin.fileno())
    process = None

    def forward(signum, frame):
        terminal.restore()
        if process is not None and process.poll() is None:
            try:
                process.send_signal(signum)
            except ProcessLookupError:
                pass
        raise SystemExit(128 + signum)

    # Install handlers before raw mode: no unhandled-signal window can leave
    # the terminal raw.
    previous = {}
    for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGQUIT):
        previous[signum] = signal.signal(signum, forward)
    try:
        try:
            terminal.enter()
            process = subprocess.Popen(command)
            status = process.wait()
        except termios.error as error:
            print(f"console: cannot enable raw terminal input: {error}",
                  file=sys.stderr)
            return 1
    finally:
        terminal.restore()
        for signum, handler in previous.items():
            signal.signal(signum, handler)

    # Match the shell convention for a child killed by a signal.
    return 128 - status if status < 0 else status


if __name__ == "__main__":
    sys.exit(main())
