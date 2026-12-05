#!/usr/bin/env python3
"""Boot MayOS in QEMU without a display, type shell commands, check the output.

The kernel's console goes to the first serial port, which QEMU connects to
our stdout pipe. Keystrokes reach the kernel one of two ways (--input):

  monitor   the QEMU monitor's sendkey command, through the PS/2 keyboard
            driver (x86, whose console input is the keyboard)
  serial    written to the serial port, i.e. QEMU's stdin (machines whose
            console is the serial port, such as aarch64)

Keys are given in QEMU's sendkey names (a, ret, backspace, ctrl-c, ...) in
both modes.

Steps are given in order on the command line:

  -c CMD     type CMD at the shell prompt and wait for the next prompt
  -k KEY     press one QEMU key (e.g. ctrl-l) and wait for the next prompt
  -K KEY     press one QEMU key without waiting (e.g. backspace mid-line)
  -C CMD     type CMD and Enter without waiting for a prompt (a command that
             keeps running, e.g. for job control)
  -w REGEX   wait until the output from here on matches REGEX
  -e REGEX   the output of the previous -c, -k or -w (or the boot log, if
             none came before it) must match REGEX (re.MULTILINE)
  -n REGEX   ... must NOT match REGEX

Example:
  qemu_shell.py --qemu "qemu-system-i386 -M pc ..." -c pwd -e '^/$' -c ps -e init

Exits non-zero if the kernel panics, hits a CPU exception, a step times out,
or an expectation fails. --log saves the full console transcript.
"""

import argparse
import os
import re
import select
import shlex
import socket
import subprocess
import sys
import tempfile
import time

BOOT_DONE = "Loader kernel success!"   # printed at the end of init_all()
PROMPT_END = " >> "
PROMPT_RE = re.compile(r"dyf@localhost:\S*$")
# ANSI escape sequences (the shell prints colours); stripped from the output
ANSI_RE = re.compile(r"\x1b\[[0-9;]*[@-~]")
ANSI_PARTIAL_RE = re.compile(r"\x1b(\[[0-9;]*)?$")
FAILURE_MARKERS = [
    "!!!!! error !!!!!",
    "Exception. System Halted",
    "!!!!! user assertion failed !!!!!",
]

SPECIAL_KEYS = {
    " ": "spc", "\n": "ret", "/": "slash", ".": "dot", "-": "minus",
    "_": "shift-minus", "=": "equal", "+": "shift-equal", ",": "comma",
    ";": "semicolon", ":": "shift-semicolon", "'": "apostrophe",
    "\"": "shift-apostrophe", "*": "shift-8", "|": "shift-backslash",
    "\\": "backslash", "<": "shift-comma", ">": "shift-dot", "~": "shift-grave_accent",
    "`": "grave_accent", "!": "shift-1", "@": "shift-2", "#": "shift-3",
    "$": "shift-4", "%": "shift-5", "&": "shift-7", "(": "shift-9", ")": "shift-0",
}


def key_name(ch):
    if "a" <= ch <= "z" or "0" <= ch <= "9":
        return ch
    if "A" <= ch <= "Z":
        return "shift-" + ch.lower()
    if ch in SPECIAL_KEYS:
        return SPECIAL_KEYS[ch]
    raise ValueError(f"no key mapping for {ch!r}")


SERIAL_KEYS = {"ret": "\r", "spc": " ", "backspace": "\x7f", "tab": "\t", "esc": "\x1b"}


def serial_bytes(key):
    """What a terminal sends for a QEMU key name."""
    if key in SERIAL_KEYS:
        return SERIAL_KEYS[key]
    if key.startswith("ctrl-") and len(key) == 6:
        return chr(ord(key[5]) & 0x1f)
    if len(key) == 1:
        return key
    raise ValueError(f"no serial mapping for key {key!r}")


class Failure(Exception):
    pass


class Session:
    def __init__(self, qemu_cmd, log_path, timeout, input_mode="monitor"):
        self.timeout = timeout
        self.serial_input = input_mode == "serial"
        self.tmpdir = tempfile.mkdtemp(prefix="mayos-")
        mon_path = os.path.join(self.tmpdir, "monitor.sock")
        cmd = shlex.split(qemu_cmd) + [
            "-display", "none",
            "-serial", "stdio",
            "-monitor", f"unix:{mon_path},server=on,wait=off",
        ]
        self.proc = subprocess.Popen(
            cmd, stdin=subprocess.PIPE if self.serial_input else subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.buf = ""
        self.pos = 0
        self.pending = ""   # an escape sequence cut off at the end of a read
        self.log = open(log_path, "w") if log_path else None
        self.mon = self._connect_monitor(mon_path)

    def _connect_monitor(self, path):
        deadline = time.monotonic() + 10
        while True:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                s.setblocking(False)
                return s
            except OSError:
                if time.monotonic() > deadline or self.proc.poll() is not None:
                    raise Failure("could not connect to the QEMU monitor")
                time.sleep(0.1)

    def _drain_monitor(self):
        try:
            while self.mon.recv(4096):
                pass
        except BlockingIOError:
            pass

    def _pump(self, timeout):
        """Read whatever console output arrives within `timeout` seconds."""
        r, _, _ = select.select([self.proc.stdout], [], [], timeout)
        if not r:
            return
        data = os.read(self.proc.stdout.fileno(), 65536)
        if not data:
            raise Failure("QEMU exited (triple fault or shutdown?)")
        text = self.pending + data.decode("latin-1").replace("\r", "")
        partial = ANSI_PARTIAL_RE.search(text)
        self.pending = partial.group(0) if partial else ""
        if partial:
            text = text[:partial.start()]
        text = ANSI_RE.sub("", text)
        self.buf += text
        if self.log:
            self.log.write(text)
            self.log.flush()

    def _check_failures(self):
        for marker in FAILURE_MARKERS:
            idx = self.buf.find(marker)
            if idx >= 0:
                # give the panic message a moment to finish printing
                end = time.monotonic() + 1
                while time.monotonic() < end:
                    self._pump(0.1)
                raise Failure("kernel reported a failure:\n" + self.buf[max(0, idx - 200):])

    def wait_for(self, needle):
        """Return the output between the current position and `needle`."""
        deadline = time.monotonic() + self.timeout
        while True:
            self._check_failures()
            idx = self.buf.find(needle, self.pos)
            if idx >= 0:
                out = self.buf[self.pos:idx]
                self.pos = idx + len(needle)
                return out
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise Failure(f"timed out waiting for {needle!r}; last output:\n"
                              + self.buf[-800:])
            self._pump(min(remaining, 0.2))

    def wait_for_re(self, regex):
        """Return the output from the current position to the end of the
        first match of `regex`."""
        pattern = re.compile(regex, re.MULTILINE)
        deadline = time.monotonic() + self.timeout
        while True:
            self._check_failures()
            m = pattern.search(self.buf, self.pos)
            if m:
                out = self.buf[self.pos:m.end()]
                self.pos = m.end()
                return out
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise Failure(f"timed out waiting for /{regex}/; last output:\n"
                              + self.buf[-800:])
            self._pump(min(remaining, 0.2))

    def wait_for_boot(self):
        """Wait until the kernel has finished initialising and shows a prompt.

        The shell starts before init_all() is done and prints a prompt in the
        middle of the boot log, so first wait for the end of initialisation.
        """
        out = self.wait_for(BOOT_DONE)
        out += BOOT_DONE + self.wait_for(PROMPT_END)
        return out

    def _send_key(self, key):
        if self.serial_input:
            os.write(self.proc.stdin.fileno(), serial_bytes(key).encode("latin-1"))
        else:
            self.mon.sendall(f"sendkey {key}\n".encode())
            self._drain_monitor()

    def type_line(self, line):
        if self.serial_input:   # a terminal sends the characters themselves
            for ch in line + "\r":
                os.write(self.proc.stdin.fileno(), ch.encode("latin-1"))
                time.sleep(0.01)
            return
        for ch in line + "\n":
            self._send_key(key_name(ch))
            time.sleep(0.03)

    def press(self, key, wait=True):
        self._send_key(key)
        if not wait:
            time.sleep(0.05)
            return None
        return self.wait_for(PROMPT_END)

    def run(self, command):
        self.type_line(command)
        out = self.wait_for(PROMPT_END)
        # drop the echoed command line and the prompt prefix that follows the output
        out = PROMPT_RE.sub("", out)
        first_nl = out.find("\n")
        return out[first_nl + 1:] if first_nl >= 0 else ""

    def close(self):
        try:
            self.mon.sendall(b"quit\n")
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()
        if self.log:
            self.log.close()


class StepAction(argparse.Action):
    def __call__(self, parser, namespace, values, option_string=None):
        steps = getattr(namespace, "steps", None) or []
        steps.append((option_string, values))
        namespace.steps = steps


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--qemu", required=True, help="QEMU command line (without display/serial/monitor)")
    p.add_argument("--log", help="write the console transcript here")
    p.add_argument("--timeout", type=float, default=120, help="seconds to wait for each step")
    p.add_argument("--input", choices=["monitor", "serial"], default="monitor",
                   help="how keys reach the kernel (see above)")
    p.add_argument("-c", "--cmd", action=StepAction, dest="steps", help="shell command to type")
    p.add_argument("-k", "--key", action=StepAction, dest="steps", help="QEMU key to press")
    p.add_argument("-K", "--key-nowait", action=StepAction, dest="steps",
                   help="QEMU key to press without waiting for a prompt")
    p.add_argument("-C", "--cmd-nowait", action=StepAction, dest="steps",
                   help="shell command to type without waiting for a prompt")
    p.add_argument("-w", "--wait", action=StepAction, dest="steps",
                   help="regex to wait for in the output")
    p.add_argument("-e", "--expect", action=StepAction, dest="steps", help="regex the output must match")
    p.add_argument("-n", "--not-expect", action=StepAction, dest="steps", help="regex the output must not match")
    args = p.parse_args()

    session = Session(args.qemu, args.log, args.timeout, args.input)
    failures = []
    try:
        output = session.wait_for_boot()
        print("[boot] reached the shell prompt")
        label = "boot"
        for kind, value in args.steps or []:
            if kind in ("-K", "--key-nowait"):
                session.press(value, wait=False)
                continue
            if kind in ("-C", "--cmd-nowait"):
                session.type_line(value)
                print(f"[cmd&] {value}")
                continue
            if kind in ("-w", "--wait"):
                label = f"wait /{value}/"
                output = session.wait_for_re(value)
                print(f"[wait] /{value}/")
                continue
            if kind in ("-c", "--cmd", "-k", "--key"):
                label = value
                if kind in ("-c", "--cmd"):
                    output = session.run(value)
                    print(f"[cmd] {value}")
                else:
                    output = session.press(value)
                    print(f"[key] {value}")
                for line in output.rstrip("\n").split("\n"):
                    print(f"      {line}")
            elif kind in ("-e", "--expect"):
                if not re.search(value, output, re.MULTILINE):
                    failures.append(f"{label}: expected /{value}/")
            else:
                if re.search(value, output, re.MULTILINE):
                    failures.append(f"{label}: did not expect /{value}/")
    except Failure as e:
        failures.append(str(e))
    finally:
        session.close()

    if failures:
        print("\nFAILED:")
        for f in failures:
            print("  " + f)
        return 1
    print("\nPASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
