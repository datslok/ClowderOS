"""Boots the kernel in QEMU, hidden, for seconds, and reports how it ended (docs/architecture/qemu-runner.md).

    python -I tools/qemu_run.py <name> [--boot <folder>] [--timeout <seconds>] [--screendump] [--visible]
        [--screen <width>x<height>] [--expect <text>] [--expect-in-order <text>] [--expect-before <first> <then>]
        [--reject <text>] [--want panicked] [--screen-when <text>] [--expect-screen <text>]
        [--monitor-when <text> <command>] [--serial-when <text> <command>]
Boots build/boot/ (make boot first), or the folder --boot names, as QEMU named claude-<name>, the serial log in
build/<name>.log; with --screendump, the screen in build/<name>.png at the time limit; with --screen-when, in
build/<name>.ppm once the serial log holds the text, read back by --expect-screen; with --monitor-when, the command
goes to QEMU's monitor once the serial log holds the text (an NMI, a machine check); with --serial-when, to the kernel
through its serial port (serial_commands). Exit code: 0 the kernel passed,
2 the time limit, 1 anything else. QEMU is closed before it returns, whatever happens.
"""

import argparse
import json
import re
import socket
import subprocess
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path

# python -I leaves the script's folder off the path; the MSYS2 finder lives beside it.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import font_build  # noqa: E402
import msys  # noqa: E402
import screen_check  # noqa: E402
import window  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[1]

# The runner's settings, each in one place.
TIMEOUT_S = 10.0
# A visible run waits for the user to close its window, at most this long, so none outlives Claude's step.
VISIBLE_TIMEOUT_S = 300.0
QUIT_GRACE_S = 2.0
# One try at QMP's port. Windows answers a port nobody listens on only after retrying, up to the whole timeout, so
# tries are short and repeated.
CONNECT_TRY_S = 0.1
# How often the serial log is read while waiting for --screen-when's text.
POLL_S = 0.05
MEMORY = "256M"
# The screen's size, named rather than left to QEMU's default (its EDID prefers 1280x800 today), so the screen tests'
# pictures stay the same: 160x50 cells of 8x16, filling it exactly. --screen sets another; past 2048x2048 QEMU's VGA
# needs more than its 16 MiB of video memory.
SCREEN = (1280, 800)
SCREEN_SIZE = re.compile(r"(\d{3,4})x(\d{3,4})")
# --progress's list of boots, run several at once (make -j): each boot that ends claims the next place, "5/27", as a
# file in PLACES, which make's boot-tests empties first (its BOOT_PLACES). Its bar as wide as tests.exe's (tests/runner.c).
PLACES = Path("build/boot-places")
BAR_WIDTH = 30

# isa-debug-exit's port: QEMU's default (0x501, two bytes). A value v the kernel writes there ends QEMU with status
# (v << 1) | 1. The kernel's pass and fail values are Asterinas's; QEMU's own errors give 1, so 0 is never written.
EXIT_PORT = 0x501
KERNEL_PASSED = 0x10
KERNEL_FAILED = 0x20
# A panic's code under the boot tests' switch (src/arch/qemu.h, QEMU_EXIT_PANICKED).
KERNEL_PANICKED = 0x30

# A run's name is part of QEMU's arguments and of file names.
NAME = re.compile(r"[a-z0-9][a-z0-9-]*")
# -smp's value: a count of CPUs, then key=count pairs (maxcpus=8 for hotplug slots), nothing else.
SMP = re.compile(r"[0-9]+(,[a-z]+=[0-9]+)*")
# A date for QEMU's battery clock, and nothing more.
DATE = re.compile(r"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}")

# The fonts the screen console draws in, read by --expect-screen to turn the picture back into text.
SCREEN_FONTS = Path("src/log/fonts")

# OVMF, the UEFI firmware, in the share folder beside QEMU's program folder.
FIRMWARE = Path("share/qemu/edk2-x86_64-code.fd")


# How a run ended: kind is "passed", "failed", "kernel code" (with the kernel's value), "QEMU failed" (with its
# status), "QEMU closed" (status 0, no code) or "timed out".
@dataclass(frozen=True)
class Outcome:
    kind: str
    code: int | None = None

    def exit_code(self):
        return {"passed": 0, "window closed": 0, "timed out": 2}.get(self.kind, 1)

    def __str__(self):
        return self.kind if self.code is None else f"{self.kind} {self.code:#x}"


def outcome_of(status):
    if status == 0:
        return Outcome("QEMU closed")
    if status == 1 or status % 2 == 0:
        return Outcome("QEMU failed", status)
    value = status >> 1
    known = {KERNEL_PASSED: Outcome("passed"), KERNEL_FAILED: Outcome("failed"), KERNEL_PANICKED: Outcome("panicked")}
    return known.get(value, Outcome("kernel code", value))


# QEMU's default CPU with RDRAND and RDSEED, which the kernel needs to seed its random numbers
# (docs/research/RANDOM.md), and x2APIC, as every real machine we aim at has it (docs/research/APIC.md); --cpu names
# another.
DEFAULT_CPU = "qemu64,+rdrand,+rdseed,+x2apic"


# QEMU's arguments (its program comes first): hidden and named as Claude's (CLAUDE.md rule 2), the boot folder as a read-only virtio disk (q35's
# IDE disk refuses a read-only backing), the serial port to a file, QMP on this machine only. With serial_port, the
# serial port is a socket on this machine instead, for commands to the kernel, and QEMU still logs it to the file.
def qemu_arguments(name, boot, log, qmp_port, firmware, visible=False, screen=SCREEN, cpu=None, smp=None,
                   serial_port=None, no_hpet=False, date=None):
    if NAME.fullmatch(name) is None:
        raise ValueError(f"a run's name is lowercase letters, digits and dashes: {name!r}")
    if date is not None and DATE.fullmatch(date) is None:
        raise ValueError(f"a date is YYYY-MM-DDThh:mm:ss: {date!r}")
    if smp is not None and SMP.fullmatch(smp) is None:
        raise ValueError(f"-smp is a count and key=count pairs: {smp!r}")
    display = [] if visible else ["-display", "none"]
    processor = ["-cpu", cpu or DEFAULT_CPU] + (["-smp", smp] if smp is not None else [])
    serial = ["-serial", f"file:{log.as_posix()}"] if serial_port is None else [
        "-chardev", f"socket,id=serial0,host=127.0.0.1,port={serial_port},server=on,wait=off,logfile={log.as_posix()}",
        "-serial", "chardev:serial0"]
    machine = "q35,hpet=off" if no_hpet else "q35"
    clock = ["-rtc", f"base={date}"] if date is not None else []
    return ["-name", f"claude-{name}"] + display + processor + clock + [
            "-machine", machine, "-m", MEMORY, "-no-reboot",
            "-drive", f"if=pflash,format=raw,readonly=on,file={firmware.as_posix()}",
            "-drive", f"if=none,id=boot,format=raw,file=fat:{boot.as_posix()},readonly=on",
            "-device", "virtio-blk-pci,drive=boot",
            "-vga", "none", "-device", f"VGA,xres={screen[0]},yres={screen[1]}",
            "-device", f"isa-debug-exit,iobase={EXIT_PORT:#x}"] + serial + [
            "-qmp", f"tcp:127.0.0.1:{qmp_port},server=on,wait=off"]


# A free port on this machine for QMP. Another program could take it before QEMU does; the run would then fail
# loudly, never quietly.
def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


# A connection to QEMU's port on this machine once QEMU listens, while alive() and before the deadline; None when it
# never does.
def connect_when_listening(port, deadline, alive):
    while time.monotonic() < deadline and alive():
        try:
            connection = socket.create_connection(("127.0.0.1", port), timeout=CONNECT_TRY_S)
        except OSError:
            continue
        connection.settimeout(QUIT_GRACE_S)
        return connection
    return None


# A command as the serial port sends it, ended by Enter's CR: printable ASCII only, which is all the kernel takes
# (docs/architecture/commands.md).
def serial_bytes(command):
    if not command or not all(" " <= character <= "~" for character in command):
        raise ValueError(f"a serial command is printable ASCII: {command!r}")
    return command.encode("ascii") + b"\r"


# The serial port's socket: commands go in; what the kernel writes comes out too, and is read and dropped, since
# QEMU logs it to the file, so the socket's buffer never fills and stalls the kernel's port.
class SerialChannel:
    def __init__(self, connection):
        self.connection = connection
        self.drain = threading.Thread(target=self.read_all, daemon=True)
        self.drain.start()

    def read_all(self):
        try:
            while self.connection.recv(4096):
                pass
        except OSError:
            pass

    def send(self, command):
        self.connection.sendall(serial_bytes(command))

    def close(self):
        self.connection.close()


# QEMU's control channel: one JSON object a line each way; events may come between replies and are skipped.
class Qmp:
    def __init__(self, connection):
        self.connection = connection
        self.lines = connection.makefile("rb")

    # Connects once QEMU listens, while alive() and before the deadline; None when it never does. Then the handshake.
    @classmethod
    def connect(cls, port, deadline, alive):
        connection = connect_when_listening(port, deadline, alive)
        if connection is None:
            return None
        qmp = cls(connection)
        qmp.read()
        qmp.execute("qmp_capabilities")
        return qmp

    def read(self):
        line = self.lines.readline()
        if not line:
            raise ConnectionError("QMP closed")
        return json.loads(line)

    # Runs a command and returns its reply. quit may close the connection before replying, as QMP's spec warns.
    def execute(self, command, arguments=None):
        message = {"execute": command} | ({"arguments": arguments} if arguments else {})
        self.connection.sendall(json.dumps(message).encode() + b"\n")
        while True:
            try:
                reply = self.read()
            except (ConnectionError, OSError):
                if command == "quit":
                    return None
                raise
            if "error" in reply:
                raise RuntimeError(f"QMP {command}: {reply['error'].get('desc')}")
            if "return" in reply:
                return reply["return"]

    def close(self):
        self.lines.close()
        self.connection.close()


# Saves the screen, in the format its file's name gives (QMP's screendump: png or ppm), then closes QEMU.
def screen_and_quit(qmp, process, screendump):
    try:
        if screendump is not None:
            qmp.execute("screendump", {"filename": str(screendump), "format": Path(screendump).suffix[1:]})
        qmp.execute("quit")
        process.wait(timeout=QUIT_GRACE_S)
    except (OSError, RuntimeError, subprocess.TimeoutExpired):
        pass


def log_holds(log, text):
    try:
        return text.encode() in Path(log).read_bytes()
    except OSError:
        return False


# Sends the first waiting command once the serial log holds its text, then the next, in order: the kernel waits for
# each (an NMI, a machine check, a command), so none is sent before it is ready. Returns those still waiting.
def send_when_logged(send, log_path, waiting):
    while waiting and log_holds(log_path, waiting[0][0]):
        send(waiting[0][1])
        waiting = waiting[1:]
    return waiting


# Runs QEMU until the kernel exits or the time limit: then the screen is saved when asked, and QMP's quit closes it,
# else a kill. With screen_when, the serial log is watched: once it holds that text, the screen is saved and QEMU
# closed at once ("screen taken"), for a kernel that waits so its screen can be checked. monitor_when, pairs of a
# text and a command, sends each command to QEMU's monitor once the log holds its text; serial_when, each to the
# kernel through its serial port. Whatever happens, QEMU is closed before this returns. program: QEMU's command, as
# a list; folder: where it runs, which relative paths start from.
def run(program, name, boot, log, firmware, timeout_s=TIMEOUT_S, screendump=None, folder=None, screen_when=None,
        visible=False, screen=SCREEN, cpu=None, smp=None, monitor_when=(), serial_when=(), no_hpet=False, date=None):
    port = free_port()
    serial_port = free_port() if serial_when else None
    arguments = qemu_arguments(name, boot, log, port, firmware, visible, screen, cpu, smp, serial_port=serial_port,
                               no_hpet=no_hpet, date=date)
    process = subprocess.Popen(program + arguments, cwd=folder, stdin=subprocess.DEVNULL)
    qmp = None
    serial = None
    log_path = Path(folder or ".") / log
    waiting = list(monitor_when)
    waiting_serial = list(serial_when)
    try:
        deadline = time.monotonic() + timeout_s
        alive = lambda: process.poll() is None  # noqa: E731
        qmp = Qmp.connect(port, deadline, alive)
        if serial_port is not None and (connection := connect_when_listening(serial_port, deadline, alive)):
            serial = SerialChannel(connection)
        while (left := deadline - time.monotonic()) > 0:
            try:
                process.wait(timeout=min(left, POLL_S) if screen_when or waiting or waiting_serial else left)
                return outcome_of(process.returncode)
            except subprocess.TimeoutExpired:
                pass
            if qmp is not None:
                waiting = send_when_logged(
                    lambda command: qmp.execute("human-monitor-command", {"command-line": command}), log_path, waiting)
            if serial is not None:
                waiting_serial = send_when_logged(serial.send, log_path, waiting_serial)
            if screen_when and qmp is not None and log_holds(log_path, screen_when):
                screen_and_quit(qmp, process, screendump)
                return Outcome("screen taken")
        if process.poll() is not None:
            return outcome_of(process.returncode)
        if qmp is not None:
            screen_and_quit(qmp, process, screendump)
        return Outcome("timed out")
    finally:
        if qmp is not None:
            qmp.close()
        if serial is not None:
            serial.close()
        if process.poll() is None:
            process.kill()
            process.wait()


# The serial log's bytes, none when there is no log; bytes, since firmware writes escapes that are not UTF-8.
def log_bytes(log):
    try:
        return log.read_bytes()
    except OSError:
        return b""


# The texts not in the serial log.
def missing_texts(log, expected):
    found = log_bytes(log)
    return [text for text in expected if text.encode() not in found]


# The texts not in the serial log after the one before them: those from the first out of order on that is missing.
def missing_in_order(log, ordered):
    found = log_bytes(log)
    at = 0
    missing = []
    for text in ordered:
        place = found.find(text.encode(), at)
        if place < 0:
            missing.append(text)
        else:
            at = place + len(text.encode())
    return missing


# The pairs (first, then) whose then is not in the serial log after first's first place.
def pairs_out_of_order(log, pairs):
    found = log_bytes(log)
    wrong = []
    for first, then in pairs:
        place = found.find(first.encode())
        if place < 0 or found.find(then.encode(), place + len(first.encode())) < 0:
            wrong.append((first, then))
    return wrong


# The texts that are in the serial log.
def found_texts(log, rejected):
    found = log_bytes(log)
    return [text for text in rejected if text.encode() in found]


# The run passes when it ended as wanted ("passed", or "panicked" for a test that panics on purpose), the kernel
# wrote every expected text and none rejected, so the serial log is checked, not only the exit code. A pass when
# another ending was wanted fails; any other outcome stands as it is.
def judged(outcome, log, expected, want="passed", rejected=(), ordered=(), pairs=()):
    if outcome.kind == want:
        if missing_texts(log, expected) or missing_in_order(log, ordered) or pairs_out_of_order(log, pairs):
            return Outcome("serial text missing")
        return Outcome("serial text rejected") if found_texts(log, rejected) else Outcome("passed")
    if outcome.kind == "passed":
        return Outcome(f"passed, not {want}")
    return outcome


def total(text):
    if not text.isdigit() or int(text) < 1:
        raise argparse.ArgumentTypeError(f"not a count of boots like 27: {text!r}")
    return int(text)


# The first free place in the folder, as (place, total), or None when all are taken. Creating a file is atomic, so
# boots ending at once never share a place, without a lock.
def claim_place(folder, count):
    folder.mkdir(parents=True, exist_ok=True)
    for number in range(1, count + 1):
        try:
            (folder / str(number)).open("x").close()
            return number, count
        except FileExistsError:
            continue
    return None


# A boot's line in the visible runner's window, in the look of tests.exe's bar (tests/progress.c).
def progress_line(position, name, outcome, seconds):
    done, total = position
    filled = done * BAR_WIDTH // total
    bar = "#" * filled + "-" * (BAR_WIDTH - filled)
    return f"[{bar}] {done * 100 // total:3d}%  {done}/{total}  {name}  {outcome} in {seconds:.1f} s"


def screen_size(text):
    match = SCREEN_SIZE.fullmatch(text)
    if match is None:
        raise argparse.ArgumentTypeError(f"not a size like 1280x800: {text!r}")
    return int(match.group(1)), int(match.group(2))


def main(arguments):
    parser = argparse.ArgumentParser(description="Boots a boot folder in QEMU, hidden unless --visible.")
    parser.add_argument("name")
    parser.add_argument("--boot", type=Path, default=Path("build/boot"))
    parser.add_argument("--timeout", type=float,
                        help=f"seconds before QEMU is closed: {TIMEOUT_S:g}, or {VISIBLE_TIMEOUT_S:g} with --visible")
    parser.add_argument("--screen", type=screen_size, default=SCREEN, metavar="WxH",
                        help=f"the screen's size, {SCREEN[0]}x{SCREEN[1]} by default")
    parser.add_argument("--visible", action="store_true",
                        help="QEMU in its own window, only when the user asks; closing it ends the run")
    parser.add_argument("--screendump", action="store_true")
    parser.add_argument("--expect", action="append", default=[], metavar="TEXT",
                        help="a text the serial log must hold for a pass (repeatable)")
    parser.add_argument("--expect-in-order", action="append", default=[], metavar="TEXT",
                        help="a text the serial log must hold after the one before it (repeatable)")
    parser.add_argument("--expect-before", action="append", default=[], nargs=2, metavar=("FIRST", "THEN"),
                        help="two texts the serial log must hold in this order (repeatable)")
    parser.add_argument("--reject", action="append", default=[], metavar="TEXT",
                        help="a text the serial log must not hold for a pass (repeatable)")
    parser.add_argument("--want", default="passed", choices=["passed", "panicked"],
                        help="how the kernel must end for a pass")
    parser.add_argument("--cpu", metavar="MODEL", help="QEMU's CPU model (-cpu), else QEMU's default")
    parser.add_argument("--smp", metavar="COUNT", help="QEMU's CPUs (-smp, as 4,maxcpus=8), else one")
    parser.add_argument("--no-hpet", action="store_true", help="q35 without its HPET (hpet=off), for the PIT")
    parser.add_argument("--date", metavar="YYYY-MM-DDThh:mm:ss", help="the battery clock's date at power-on, else now")
    parser.add_argument("--screen-when", metavar="TEXT",
                        help="once the serial log holds TEXT, save the screen as build/<name>.ppm and close QEMU")
    parser.add_argument("--monitor-when", action="append", default=[], nargs=2, metavar=("TEXT", "COMMAND"),
                        help="once the serial log holds TEXT, QEMU's monitor runs COMMAND (repeatable, in order)")
    parser.add_argument("--serial-when", action="append", default=[], nargs=2, metavar=("TEXT", "COMMAND"),
                        help="once the serial log holds TEXT, COMMAND goes to the kernel through its serial port "
                             "(repeatable, in order; needs serial_commands on its command line)")
    parser.add_argument("--expect-screen", action="append", default=[], metavar="TEXT",
                        help="a text the screen must show, '#rrggbb text' in that colour (repeatable)")
    parser.add_argument("--progress", type=total, metavar="TOTAL",
                        help="this boot is one of a list of TOTAL: its line goes to the window's screen "
                             "(tools/window.py), at the next free place")
    options = parser.parse_args(arguments)
    started = time.monotonic()
    qemu = msys.program("qemu-system-x86_64")
    if qemu is None:
        print("qemu: qemu-system-x86_64 was not found: install it with MSYS2 (pacman)")
        return 1
    boot = options.boot
    if not (REPO_ROOT / boot / "EFI/BOOT/BOOTX64.EFI").is_file():
        print(f"qemu: {boot.as_posix()}/ is missing: run make boot")
        return 1
    log = Path(f"build/{options.name}.log")
    screendump = REPO_ROOT / f"build/{options.name}.png" if options.screendump else None
    want = options.want
    if options.screen_when:
        screendump, want = REPO_ROOT / f"build/{options.name}.ppm", "screen taken"
    firmware = Path(qemu).resolve().parents[1] / FIRMWARE
    # QEMU runs from the repo root with relative paths: in fat:<folder>, a drive letter's colon would end the path.
    timeout_s = options.timeout or (VISIBLE_TIMEOUT_S if options.visible else TIMEOUT_S)
    outcome = judged(run([qemu], options.name, boot, log, firmware, timeout_s, screendump, REPO_ROOT,
                         screen_when=options.screen_when, visible=options.visible, screen=options.screen,
                         cpu=options.cpu, smp=options.smp,
                         monitor_when=[tuple(pair) for pair in options.monitor_when],
                         serial_when=[tuple(pair) for pair in options.serial_when], no_hpet=options.no_hpet,
                         date=options.date), log,
                     options.expect, want, options.reject, options.expect_in_order,
                     [tuple(pair) for pair in options.expect_before])
    if options.visible and outcome.kind == "QEMU closed":
        outcome = Outcome("window closed")
    for text in missing_texts(log, options.expect) if outcome.kind == "serial text missing" else []:
        print(f"qemu: not in the serial log: {ascii(text)}")
    for text in missing_in_order(log, options.expect_in_order) if outcome.kind == "serial text missing" else []:
        print(f"qemu: not in the serial log after the text before it: {ascii(text)}")
    pairs = [tuple(pair) for pair in options.expect_before]
    for first, then in pairs_out_of_order(log, pairs) if outcome.kind == "serial text missing" else []:
        print(f"qemu: not in the serial log in this order: {ascii(first)}, then {ascii(then)}")
    for text in found_texts(log, options.reject) if outcome.kind == "serial text rejected" else []:
        print(f"qemu: in the serial log, rejected: {ascii(text)}")
    if outcome.kind == "passed" and options.expect_screen:
        fonts = [font_build.parse(path.read_text(encoding="utf-8")) for path in
                 sorted((REPO_ROOT / SCREEN_FONTS).glob("*.font"))]
        for text in (missing := screen_check.missing_texts(screendump, fonts, options.expect_screen)):
            print(f"qemu: not on the screen: {ascii(text)}")
        outcome = Outcome("screen text missing") if missing else outcome
    print(f"qemu: {outcome}; serial log {log.as_posix()}" + (f"; screen {screendump}" if screendump else ""))
    if options.progress is not None:
        position = claim_place(PLACES, options.progress)
        if position is None:
            print(f"qemu: every place in {PLACES.as_posix()}/ is taken: the list's total is too small")
        else:
            window.write(progress_line(position, options.name, outcome, time.monotonic() - started))
    return outcome.exit_code()



if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
