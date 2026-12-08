"""Tests of tools/qemu_run.py, the QEMU runner. A stand-in for QEMU speaks QMP, so no real QEMU starts.

Run from the repo root: python -I tools/test_qemu_run.py (docs/architecture/qemu-runner.md)
"""

import json
import os
import socket
import sys
import tempfile
import threading
import time
import unittest
import unittest.mock
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import qemu_run  # noqa: E402

# The stand-in: started with QEMU's arguments, it serves QMP on the -qmp port and behaves as FAKE_QEMU says:
# "exit:N" exits with N at once; "serve" answers QMP and quits on quit; "deaf" answers QMP but ignores quit. With a
# serial socket (-chardev socket), it serves that too, and writes what it receives to serial.txt.
STAND_IN = r'''
import json, os, re, socket, sys, threading, time
mode = os.environ["FAKE_QEMU"]
if mode.startswith("exit:"):
    sys.exit(int(mode[5:]))
serial = re.search(r"socket,id=serial0,host=127\.0\.0\.1,port=(\d+),server=on,wait=off", " ".join(sys.argv))
if serial is not None:
    serial_server = socket.create_server(("127.0.0.1", int(serial.group(1))))
    def receive():
        connection, _ = serial_server.accept()
        connection.sendall(b"output the runner drains\r\n")
        while data := connection.recv(256):
            with open("serial.txt", "ab") as received:
                received.write(data)
    threading.Thread(target=receive, daemon=True).start()
port = int(re.search(r"tcp:127\.0\.0\.1:(\d+),server=on,wait=off", " ".join(sys.argv)).group(1))
server = socket.create_server(("127.0.0.1", port))
connection, _ = server.accept()
stream = connection.makefile("rwb")
def send(message):
    stream.write(json.dumps(message).encode() + b"\r\n")
    stream.flush()
send({"QMP": {"version": {}, "capabilities": []}})
for line in stream:
    command = json.loads(line)
    name = command["execute"]
    with open("commands.txt", "a", encoding="utf-8") as commands:
        commands.write(json.dumps(command) + "\n")
    if name != "qmp_capabilities":
        # An event before the reply, as QEMU may send one: the runner must skip it.
        send({"event": "RESUME", "data": {}, "timestamp": {"seconds": 0, "microseconds": 0}})
    if name == "screendump":
        open(command["arguments"]["filename"], "wb").write(command["arguments"]["format"].encode())
    send({"return": {}})
    if name == "quit" and mode == "serve":
        sys.exit(0)
time.sleep(60)
'''


class Command(unittest.TestCase):
    def setUp(self):
        self.command = qemu_run.qemu_arguments("boot", Path("build/boot"), Path("build/boot.log"), 4444, Path("fw.fd"))
        self.line = " ".join(self.command)

    # Rule 2: hidden, named as Claude's, so the hooks and the user can tell its QEMUs apart.
    def test_hidden_and_named(self):
        self.assertIn("-display none", self.line)
        self.assertIn("-name claude-boot", self.line)

    # --visible, only when the user asks: QEMU's own window, still named as Claude's (its title too).
    def test_a_visible_run_shows_a_window(self):
        line = " ".join(qemu_run.qemu_arguments("look", Path("build/boot"), Path("b.log"), 4444, Path("fw.fd"),
                                                visible=True))
        self.assertNotIn("-display", line)
        self.assertIn("-name claude-look", line)

    # One screen of a named size, not QEMU's default, so the screen tests' pictures stay the same.
    def test_the_screen_has_a_named_size(self):
        self.assertIn("-vga none -device VGA,xres=1280,yres=800", self.line)
        line = " ".join(qemu_run.qemu_arguments("big", Path("b"), Path("b.log"), 4444, Path("fw.fd"),
                                                screen=(2560, 1440)))
        self.assertIn("-device VGA,xres=2560,yres=1440", line)

    # QEMU's default CPU with RDRAND, RDSEED and x2APIC unless one is named: --cpu max has what the default lacks (1 GiB
    # pages, SMEP, SMAP), so the kernel's paths for them run too.
    def test_the_cpu_is_qemus_default_with_random_and_x2apic_unless_named(self):
        self.assertIn("-cpu qemu64,+rdrand,+rdseed,+x2apic", self.line)
        line = " ".join(qemu_run.qemu_arguments("max", Path("b"), Path("b.log"), 4444, Path("fw.fd"), cpu="max"))
        self.assertIn("-cpu max", line)

    # One CPU, QEMU's default, unless --smp names more, hotplug slots too (maxcpus), so the MADT lists them.
    def test_one_cpu_unless_smp_names_more(self):
        self.assertNotIn("-smp", self.line)
        line = " ".join(qemu_run.qemu_arguments("smp", Path("b"), Path("b.log"), 4444, Path("fw.fd"),
                                                smp="4,maxcpus=8"))
        self.assertIn("-smp 4,maxcpus=8", line)

    # q35 with its HPET unless --no-hpet takes it away, for the PIT's shared timer (docs/architecture/time.md).
    def test_hpet_unless_no_hpet(self):
        self.assertIn("-machine q35 ", self.line)
        line = " ".join(qemu_run.qemu_arguments("pit", Path("b"), Path("b.log"), 4444, Path("fw.fd"), no_hpet=True))
        self.assertIn("-machine q35,hpet=off ", line)

    # The PC's own date unless --date sets one; nothing but a date reaches QEMU's command line.
    def test_the_date_only_when_given(self):
        self.assertNotIn("-rtc", self.line)
        arguments = ("rtc", Path("b"), Path("b.log"), 4444, Path("fw.fd"))
        line = " ".join(qemu_run.qemu_arguments(*arguments, date="2028-02-29T23:59:50"))
        self.assertIn("-rtc base=2028-02-29T23:59:50 ", line)
        for date in ["", "now", "2028-02-29", "2028-02-29T23:59:50,clock=vm"]:
            with self.assertRaises(ValueError):
                qemu_run.qemu_arguments(*arguments, date=date)

    # Only counts and key=count pairs reach QEMU's command line.
    def test_a_bad_smp_is_refused(self):
        for smp in ["", "four", "4;quit", "4,maxcpus=8,", "4,-x=1"]:
            with self.assertRaises(ValueError):
                qemu_run.qemu_arguments("smp", Path("b"), Path("b.log"), 4444, Path("fw.fd"), smp=smp)

    # The boot folder as a read-only virtio disk: q35's IDE disk refuses a read-only folder.
    def test_boot_folder_is_a_read_only_virtio_disk(self):
        self.assertIn("file=fat:build/boot,readonly=on", self.line)
        self.assertIn("-device virtio-blk-pci,drive=boot", self.line)

    # Commands to send need the serial port on a socket, this machine only; QEMU still writes it all to the log.
    def test_serial_commands_put_the_port_on_a_socket_that_still_logs(self):
        command = qemu_run.qemu_arguments("boot", Path("build/boot"), Path("build/boot.log"), 4444, Path("fw.fd"),
                                          serial_port=5555)
        line = " ".join(command)
        self.assertIn("-chardev socket,id=serial0,host=127.0.0.1,port=5555,server=on,wait=off,"
                      "logfile=build/boot.log", line)
        self.assertIn("-serial chardev:serial0", line)
        self.assertNotIn("-serial file:", line)

    def test_serial_qmp_firmware_and_exit_device(self):
        self.assertIn("-serial file:build/boot.log", self.line)
        self.assertIn("-qmp tcp:127.0.0.1:4444,server=on,wait=off", self.line)
        self.assertIn("if=pflash,format=raw,readonly=on,file=fw.fd", self.line)
        self.assertIn(f"-device isa-debug-exit,iobase={qemu_run.EXIT_PORT:#x}", self.line)
        self.assertIn("-no-reboot", self.line)

    # A name becomes part of QEMU's arguments and file names: letters, digits and dashes only.
    def test_odd_names_are_refused(self):
        for name in ["", "a b", "x,guest=y", "../up"]:
            with self.assertRaises(ValueError, msg=name):
                qemu_run.qemu_arguments(name, Path("b"), Path("l"), 1, Path("f"))


class Decoding(unittest.TestCase):
    # isa-debug-exit turns the kernel's value v into QEMU's status (v << 1) | 1; QEMU's own errors are 1.
    def test_statuses(self):
        self.assertEqual(qemu_run.outcome_of(0x21), qemu_run.Outcome("passed"))
        self.assertEqual(qemu_run.outcome_of(0x41), qemu_run.Outcome("failed"))
        self.assertEqual(qemu_run.outcome_of(0x61), qemu_run.Outcome("panicked"))
        self.assertEqual(qemu_run.outcome_of(0x0b), qemu_run.Outcome("kernel code", 5))
        self.assertEqual(qemu_run.outcome_of(1), qemu_run.Outcome("QEMU failed", 1))
        self.assertEqual(qemu_run.outcome_of(0), qemu_run.Outcome("QEMU closed"))
        self.assertEqual(qemu_run.outcome_of(4), qemu_run.Outcome("QEMU failed", 4))

    # The runner's own exit code: 0 only when the kernel passed, 2 for the time limit, 1 for the rest.
    def test_exit_codes(self):
        self.assertEqual(qemu_run.Outcome("passed").exit_code(), 0)
        self.assertEqual(qemu_run.Outcome("timed out").exit_code(), 2)
        for kind in ["failed", "kernel code", "QEMU failed", "QEMU closed"]:
            self.assertEqual(qemu_run.Outcome(kind).exit_code(), 1, kind)


class SerialLog(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.log = Path(folder.name) / "boot.log"

    # A passed run still fails when a text the kernel should have written is not in its serial log.
    def test_a_passed_run_needs_every_expected_text(self):
        self.log.write_bytes(b"BdsDxe: loading\r\nWhisker\r\nmore\r\n")
        passed = qemu_run.Outcome("passed")
        self.assertEqual(qemu_run.judged(passed, self.log, ["Whisker", "more"]), passed)
        self.assertEqual(qemu_run.judged(passed, self.log, []), passed)
        self.assertEqual(qemu_run.judged(passed, self.log, ["Whisker", "Kernel panic"]),
                         qemu_run.Outcome("serial text missing"))
        self.assertEqual(qemu_run.missing_texts(self.log, ["Whisker", "Kernel panic", "none"]),
                         ["Kernel panic", "none"])

    # --expect-in-order: each text after the one before it; one out of order is missing from there on, and so fails
    # the run as a missing one does.
    def test_texts_in_order_must_come_in_that_order(self):
        self.log.write_bytes(b"panic\r\ntrace\r\nbacktrace\r\nend\r\n")
        self.assertEqual(qemu_run.missing_in_order(self.log, ["panic", "trace", "end"]), [])
        self.assertEqual(qemu_run.missing_in_order(self.log, ["trace", "panic", "end"]), ["panic"])
        self.assertEqual(qemu_run.missing_in_order(self.log, ["backtrace", "trace"]), ["trace"])
        self.assertEqual(qemu_run.missing_in_order(self.log, ["end", "absent"]), ["absent"])
        passed = qemu_run.Outcome("passed")
        self.assertEqual(qemu_run.judged(passed, self.log, [], ordered=["panic", "end"]), passed)
        self.assertEqual(qemu_run.judged(passed, self.log, [], ordered=["end", "panic"]),
                         qemu_run.Outcome("serial text missing"))

    # --expect-before: pairs, for texts whose order among themselves is not fixed (cores answering in any order); a
    # pair out of order, or with a text missing, fails the run as a missing text does.
    def test_each_pair_must_come_in_its_order(self):
        self.log.write_bytes(b"panic\r\ncpu 2\r\ncpu 1\r\n")
        self.assertEqual(qemu_run.pairs_out_of_order(self.log, [("panic", "cpu 1"), ("panic", "cpu 2")]), [])
        self.assertEqual(qemu_run.pairs_out_of_order(self.log, [("cpu 1", "cpu 2"), ("panic", "cpu 3")]),
                         [("cpu 1", "cpu 2"), ("panic", "cpu 3")])
        passed = qemu_run.Outcome("passed")
        self.assertEqual(qemu_run.judged(passed, self.log, [], pairs=[("panic", "cpu 2")]), passed)
        self.assertEqual(qemu_run.judged(passed, self.log, [], pairs=[("cpu 2", "panic")]),
                         qemu_run.Outcome("serial text missing"))

    # Bytes that are not UTF-8 (firmware's escapes) do not stop the search.
    def test_any_bytes_are_searched(self):
        self.log.write_bytes(b"\x1b[2J\xff\xfeWhisker\r\n")
        self.assertEqual(qemu_run.missing_texts(self.log, ["Whisker"]), [])

    def test_a_missing_log_has_no_text(self):
        self.assertEqual(qemu_run.missing_texts(self.log, ["Whisker"]), ["Whisker"])

    # A run that did not pass keeps its own outcome: the log is only judged after a pass.
    def test_only_a_passed_run_is_judged(self):
        failed = qemu_run.Outcome("failed")
        self.assertEqual(qemu_run.judged(failed, self.log, ["Whisker"]), failed)

    def test_a_missing_text_fails_the_run(self):
        self.assertEqual(qemu_run.Outcome("serial text missing").exit_code(), 1)

    # A boot test that panics on purpose wants "panicked": then a panic with its texts passes, and so does nothing else.
    def test_a_wanted_panic_passes_with_its_texts(self):
        self.log.write_bytes(b"Kernel panic - not syncing: test\r\n")
        panicked = qemu_run.Outcome("panicked")
        self.assertEqual(qemu_run.judged(panicked, self.log, ["not syncing"], "panicked"), qemu_run.Outcome("passed"))
        self.assertEqual(qemu_run.judged(panicked, self.log, ["absent"], "panicked"),
                         qemu_run.Outcome("serial text missing"))
        self.assertEqual(qemu_run.judged(panicked, self.log, ["not syncing"]), panicked)

    # A rejected text in the log fails a run that otherwise passed: what must not be printed (a call stack walked from
    # the wrong frame) is checked too.
    def test_a_rejected_text_fails_the_run(self):
        self.log.write_bytes(b"Kernel panic\r\n #0 interruptCommon+0x10/0x40\r\n")
        panicked = qemu_run.Outcome("panicked")
        self.assertEqual(qemu_run.judged(panicked, self.log, ["Kernel panic"], "panicked", ["interruptCommon"]),
                         qemu_run.Outcome("serial text rejected"))
        self.assertEqual(qemu_run.judged(panicked, self.log, ["Kernel panic"], "panicked", ["kernelMain"]),
                         qemu_run.Outcome("passed"))
        self.assertEqual(qemu_run.found_texts(self.log, ["interruptCommon", "kernelMain"]), ["interruptCommon"])
        self.assertEqual(qemu_run.Outcome("serial text rejected").exit_code(), 1)

    def test_a_pass_when_a_panic_is_wanted_fails(self):
        outcome = qemu_run.judged(qemu_run.Outcome("passed"), self.log, [], "panicked")
        self.assertEqual(outcome, qemu_run.Outcome("passed, not panicked"))
        self.assertEqual(outcome.exit_code(), 1)
        failed = qemu_run.Outcome("failed")
        self.assertEqual(qemu_run.judged(failed, self.log, [], "panicked"), failed)


class Running(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.stand_in = self.folder / "stand_in.py"
        self.stand_in.write_text(STAND_IN, encoding="utf-8")
        self.addCleanup(os.environ.pop, "FAKE_QEMU", None)

    def run_stand_in(self, mode, timeout_s=1.0, screendump=None, screen_when=None, monitor_when=(), serial_when=()):
        os.environ["FAKE_QEMU"] = mode
        start = time.monotonic()
        outcome = qemu_run.run([sys.executable, "-I", str(self.stand_in)], "test", self.folder, self.folder / "log",
                               Path("fw.fd"), timeout_s, screendump, folder=self.folder, screen_when=screen_when,
                               monitor_when=monitor_when, serial_when=serial_when)
        return outcome, time.monotonic() - start

    # Each serial command goes to the kernel once the log holds its text, once, in order, ended by Enter's CR; one
    # whose text never comes is never sent, nor any after it.
    def test_serial_commands_follow_the_log(self):
        (self.folder / "log").write_bytes(b"BdsDxe\r\n[    1.000000] command: listening on COM1\r\n")
        when = [("listening", "memory"), ("COM1", "help"), ("never written", "panic"), ("listening", "quit")]
        outcome, _ = self.run_stand_in("serve", timeout_s=1.0, serial_when=when)
        self.assertEqual(outcome, qemu_run.Outcome("timed out"))
        self.assertEqual((self.folder / "serial.txt").read_bytes(), b"memory\rhelp\r")

    # Only printable ASCII reaches the kernel, which refuses anything else anyway.
    def test_a_serial_command_that_is_not_plain_text_is_refused(self):
        for command in ["mem\x1bory", "café", "a\rb", ""]:
            with self.subTest(command=command), self.assertRaises(ValueError):
                qemu_run.serial_bytes(command)
        self.assertEqual(qemu_run.serial_bytes("settings log_level"), b"settings log_level\r")

    # The monitor commands the stand-in was sent, in order.
    def monitor_commands(self):
        path = self.folder / "commands.txt"
        lines = path.read_text(encoding="utf-8").splitlines() if path.exists() else []
        return [json.loads(line)["arguments"]["command-line"] for line in lines
                if json.loads(line)["execute"] == "human-monitor-command"]

    # Each command goes to QEMU's monitor once the serial log holds its text, once, in order; one whose text never
    # comes is never sent, nor any after it.
    def test_monitor_commands_follow_the_log(self):
        (self.folder / "log").write_bytes(b"BdsDxe\r\n[    1.000000] boot: test-nmi-wait: waiting for an NMI\r\n")
        when = [("waiting for an NMI", "nmi"), ("waiting", "info registers"), ("never written", "mce 0 1 0 0 0 0"),
                ("waiting", "after the missing one")]
        outcome, _ = self.run_stand_in("serve", timeout_s=1.0, monitor_when=when)
        self.assertEqual(outcome, qemu_run.Outcome("timed out"))
        self.assertEqual(self.monitor_commands(), ["nmi", "info registers"])

    # Once the serial log holds the text, the screen is saved (in the format its name gives) and QEMU closed, well
    # before the time limit.
    def test_the_screen_is_taken_when_the_log_shows_the_text(self):
        (self.folder / "log").write_bytes(b"BdsDxe\r\n[    0.000000] boot: test-screen: drawn\r\n")
        picture = self.folder / "screen.ppm"
        outcome, took = self.run_stand_in("serve", timeout_s=5.0, screendump=picture, screen_when="test-screen: drawn")
        self.assertEqual(outcome, qemu_run.Outcome("screen taken"))
        self.assertEqual(picture.read_bytes(), b"ppm")
        self.assertLess(took, 3.0)

    # Without the text, the run waits for the time limit as before.
    def test_without_the_text_the_run_times_out(self):
        (self.folder / "log").write_bytes(b"BdsDxe\r\n")
        outcome, _ = self.run_stand_in("serve", timeout_s=0.5, screendump=self.folder / "s.ppm", screen_when="drawn")
        self.assertEqual(outcome, qemu_run.Outcome("timed out"))

    # The screen's size, the window, the CPU and the CPUs' count reach QEMU's arguments.
    def test_the_screen_window_and_cpu_reach_qemu(self):
        os.environ["FAKE_QEMU"] = f"exit:{0x21}"
        with unittest.mock.patch.object(qemu_run, "qemu_arguments", wraps=qemu_run.qemu_arguments) as arguments:
            qemu_run.run([sys.executable, "-I", str(self.stand_in)], "test", self.folder, self.folder / "log",
                         Path("fw.fd"), 1.0, screen=(2560, 1440), visible=True, cpu="max", smp="4")
        self.assertEqual(arguments.call_args.args[5:], (True, (2560, 1440), "max", "4"))

    # The kernel's code, through QEMU's exit status, before the time limit.
    def test_a_kernel_exit_is_decoded(self):
        outcome, took = self.run_stand_in(f"exit:{0x21}")
        self.assertEqual(outcome, qemu_run.Outcome("passed"))
        self.assertLess(took, 1.0)

    # At the time limit, QMP's quit closes it, the screen saved first when asked.
    def test_the_time_limit_quits_with_a_screendump(self):
        picture = self.folder / "screen.png"
        outcome, took = self.run_stand_in("serve", screendump=picture)
        self.assertEqual(outcome, qemu_run.Outcome("timed out"))
        self.assertEqual(picture.read_bytes(), b"png")
        self.assertLess(took, 1.0 + qemu_run.QUIT_GRACE_S)

    # A QEMU deaf to quit is killed, never left running.
    def test_a_deaf_qemu_is_killed(self):
        outcome, took = self.run_stand_in("deaf", timeout_s=0.5)
        self.assertEqual(outcome, qemu_run.Outcome("timed out"))
        self.assertLess(took, 0.5 + qemu_run.QUIT_GRACE_S + 1.0)

    # An error inside the runner after QEMU started still leaves no QEMU behind.
    def test_an_error_still_kills(self):
        started = []
        real_popen = qemu_run.subprocess.Popen

        def popen(*arguments, **options):
            started.append(real_popen(*arguments, **options))
            return started[-1]

        def connect(*arguments):
            raise RuntimeError("planted")

        with unittest.mock.patch.object(qemu_run.subprocess, "Popen", popen), \
                unittest.mock.patch.object(qemu_run.Qmp, "connect", connect):
            with self.assertRaises(RuntimeError):
                self.run_stand_in("deaf")
        self.assertEqual(len(started), 1)
        self.assertIsNotNone(started[0].poll())


class Options(unittest.TestCase):
    def main(self, *arguments):
        with unittest.mock.patch.object(qemu_run.msys, "program", lambda name: "qemu"), \
                unittest.mock.patch.object(qemu_run, "run", return_value=qemu_run.Outcome("passed")) as run, \
                unittest.mock.patch("sys.stdout"):
            return qemu_run.main(list(arguments)), run

    # The boot folder is build/boot/ unless --boot names another (the boot test's), checked before QEMU starts.
    def test_the_boot_folder(self):
        code, run = self.main("check")
        self.assertEqual((code, run.call_args.args[2]), (0, Path("build/boot")))
        code, run = self.main("check", "--boot", "build/no-such-folder")
        self.assertEqual(code, 1)
        run.assert_not_called()

    # --screen-when takes the screen as PPM and wants that ending; --expect-screen then checks the picture, and a text
    # missing from it fails the run.
    def visible_main(self, outcome, *arguments):
        with unittest.mock.patch.object(qemu_run.msys, "program", lambda name: "qemu"), \
                unittest.mock.patch.object(qemu_run, "run", return_value=outcome) as run, \
                unittest.mock.patch("sys.stdout"):
            return qemu_run.main(list(arguments)), run

    # A visible run waits for the user, up to VISIBLE_TIMEOUT_S unless --timeout says otherwise; the user closing
    # the window is its normal end.
    def test_a_visible_run(self):
        code, run = self.visible_main(qemu_run.Outcome("QEMU closed"), "look", "--visible")
        self.assertEqual(run.call_args.kwargs["visible"], True)
        self.assertEqual(run.call_args.args[5], qemu_run.VISIBLE_TIMEOUT_S)
        self.assertEqual(code, 0)
        code, run = self.visible_main(qemu_run.Outcome("timed out"), "look", "--visible", "--timeout", "30")
        self.assertEqual(run.call_args.args[5], 30.0)
        self.assertEqual(code, 2)
        code, run = self.visible_main(qemu_run.Outcome("QEMU closed"), "look")
        self.assertEqual(run.call_args.kwargs["visible"], False)
        self.assertEqual(run.call_args.args[5], qemu_run.TIMEOUT_S)
        self.assertEqual(code, 1)

    def screen_main(self, screen_missing, *arguments):
        with unittest.mock.patch.object(qemu_run.msys, "program", lambda name: "qemu"), \
                unittest.mock.patch.object(qemu_run, "run", return_value=qemu_run.Outcome("screen taken")) as run, \
                unittest.mock.patch.object(qemu_run, "missing_texts", return_value=[]), \
                unittest.mock.patch.object(qemu_run.screen_check, "missing_texts", return_value=screen_missing), \
                unittest.mock.patch("sys.stdout"):
            return qemu_run.main(list(arguments)), run

    # --screen names the size; a malformed one is refused before QEMU starts.
    def test_the_screen_size_option(self):
        code, run = self.main("big", "--screen", "2560x1440")
        self.assertEqual((code, run.call_args.kwargs["screen"]), (0, (2560, 1440)))
        code, run = self.main("big")
        self.assertEqual(run.call_args.kwargs["screen"], qemu_run.SCREEN)
        with unittest.mock.patch("sys.stderr"), self.assertRaises(SystemExit):
            self.main("big", "--screen", "huge")

    # --monitor-when TEXT COMMAND, repeatable, reaches the run as pairs in order.
    def test_the_monitor_option(self):
        code, run = self.main("nmi", "--monitor-when", "waiting", "nmi", "--monitor-when", "later", "mce 0 1 0 0 0 0")
        self.assertEqual(run.call_args.kwargs["monitor_when"], [("waiting", "nmi"), ("later", "mce 0 1 0 0 0 0")])
        code, run = self.main("plain")
        self.assertEqual(run.call_args.kwargs["monitor_when"], [])

    # --serial-when TEXT COMMAND, repeatable, reaches the run as pairs in order.
    def test_the_serial_option(self):
        code, run = self.main("commands", "--serial-when", "listening", "memory", "--serial-when", "Node", "quit")
        self.assertEqual(run.call_args.kwargs["serial_when"], [("listening", "memory"), ("Node", "quit")])
        code, run = self.main("plain")
        self.assertEqual(run.call_args.kwargs["serial_when"], [])

    def test_the_screen_options(self):
        code, run = self.screen_main([], "look", "--screen-when", "drawn", "--expect-screen", "#e0b846 warn")
        self.assertEqual(run.call_args.args[6], qemu_run.REPO_ROOT / "build/look.ppm")
        self.assertEqual(run.call_args.kwargs["screen_when"], "drawn")
        self.assertEqual(code, 0)
        code, _ = self.screen_main(["#e0b846 warn"], "look", "--screen-when", "drawn", "--expect-screen", "#e0b846 warn")
        self.assertEqual(code, 1)


class Progress(unittest.TestCase):
    # The bar's look, as tests.exe draws it (tests/progress.c): 30 wide, the share, the place, then the boot's end.
    def test_the_line(self):
        line = qemu_run.progress_line((5, 27), "boot-xapic-test", qemu_run.Outcome("passed"), 3.14)
        self.assertEqual(line, "[#####-------------------------]  18%  5/27  boot-xapic-test  passed in 3.1 s")
        line = qemu_run.progress_line((27, 27), "boot-test", qemu_run.Outcome("timed out"), 10.0)
        self.assertEqual(line, "[##############################] 100%  27/27  boot-test  timed out in 10.0 s")

    def test_the_total_is_checked(self):
        self.assertEqual(qemu_run.total("27"), 27)
        for text in ["0", "-1", "5/27", "a", ""]:
            with self.assertRaises(qemu_run.argparse.ArgumentTypeError):
                qemu_run.total(text)

    # Boots finishing at once each get their own place, in the order they finish: the first free number, taken by
    # creating its file, which only one can do. Places taken before are skipped; past the total there is none.
    def test_places_are_claimed_once_each(self):
        with tempfile.TemporaryDirectory() as folder:
            places = Path(folder) / "places"
            self.assertEqual(qemu_run.claim_place(places, 3), (1, 3))
            (places / "2").touch()
            self.assertEqual(qemu_run.claim_place(places, 3), (3, 3))
            self.assertIsNone(qemu_run.claim_place(places, 3))

    def test_places_claimed_by_threads_at_once_are_all_different(self):
        with tempfile.TemporaryDirectory() as folder:
            places, claimed = Path(folder) / "places", []
            threads = [threading.Thread(target=lambda: claimed.append(qemu_run.claim_place(places, 8)))
                       for _ in range(8)]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
            self.assertEqual(sorted(claimed), [(n, 8) for n in range(1, 9)])

    def main(self, *arguments, places=None):
        with unittest.mock.patch.object(qemu_run.msys, "program", lambda name: "qemu"), \
                unittest.mock.patch.object(qemu_run, "run", return_value=qemu_run.Outcome("passed")), \
                unittest.mock.patch.object(qemu_run.window, "write") as write, \
                unittest.mock.patch.object(qemu_run, "PLACES", places or Path("unused")), \
                unittest.mock.patch.object(qemu_run.time, "monotonic", side_effect=[100.0, 103.5]), \
                unittest.mock.patch("sys.stdout"):
            return qemu_run.main(list(arguments)), write

    # The window hears of a boot only when the run is one of a list; its place is the next free one when it ends,
    # and the time is from start to end.
    def test_the_window_gets_a_line_with_a_place(self):
        with tempfile.TemporaryDirectory() as folder:
            places = Path(folder) / "places"
            places.mkdir()
            (places / "1").touch()
            code, write = self.main("check", "--progress", "3", places=places)
            self.assertEqual(code, 0)
            write.assert_called_once_with("[####################----------]  66%  2/3  check  passed in 3.5 s")
        _, write = self.main("check")
        write.assert_not_called()


class Qmp(unittest.TestCase):
    # quit may close the connection before its reply: QMP's spec says to expect that.
    def test_quit_accepts_a_closed_connection(self):
        server = socket.create_server(("127.0.0.1", 0))
        port = server.getsockname()[1]

        def serve():
            connection, _ = server.accept()
            connection.sendall(b'{"QMP": {"version": {}, "capabilities": []}}\r\n')
            connection.recv(1000)
            connection.sendall(b'{"return": {}}\r\n')
            connection.recv(1000)
            connection.close()

        thread = threading.Thread(target=serve)
        thread.start()
        qmp = qemu_run.Qmp.connect(port, time.monotonic() + 5, lambda: True)
        qmp.execute("quit")
        thread.join()
        server.close()


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
