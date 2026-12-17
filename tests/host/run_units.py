#!/usr/bin/env python3
"""Exercise SAM, passive and fixed-unit paths through the production UART parser."""
from contextlib import contextmanager
from pathlib import Path
import os
import pty
import re
import select
import subprocess
import tempfile
import time

from run_host_tests import ESPHOME, Frame, LogCollector, build_frame, crc16, wait_for


HERE = Path(__file__).resolve().parent
NAME = "infinitesp-units-test"
PROGRAM = HERE / ".esphome" / "build" / NAME / ".pioenvs" / NAME / "program"
UART = Path("/tmp/infinitesp-units-uart")
COMMAND = Path("/tmp/infinitesp-units-command")
ROW = bytes((72, 82, 0, 0, 0, 0, 0)) * 5
SAFE_ROW = ROW[:28] + bytes((68, 78)) + ROW[30:]
COMFORT_WRITE = build_frame(0x20, 1, 0x92, 1, 0x0C, bytes.fromhex("00400A") + SAFE_ROW)


class Session:
    def __init__(self, fd, log):
        self.fd = fd
        self.log = log
        self.index = 0
        self.rx = bytearray()

    def send(self, register, data, *, src=0x20, dst=0x92, func=0x06):
        payload = bytes((0, register >> 8, register & 0xFF)) + bytes(data)
        os.write(self.fd, build_frame(dst, 1, src, 1, func, payload))

    def probe(self, action="observe"):
        self.index += 1
        with tempfile.NamedTemporaryFile(dir=COMMAND.parent, mode="w", delete=False) as f:
            f.write(f"{self.index} {action}\n")
        os.replace(f.name, COMMAND)
        marker = f"PROBE {self.index} "
        if not wait_for(lambda: self.log.has(marker), 5, marker):
            raise TimeoutError(marker)
        result = self.log.last_matching(marker)
        match = re.search(r"c=(\d) known=(\d) result=(-?\d+) seq=(\d+) reason=(\S+)", result)
        if match is None:
            raise AssertionError(result)
        celsius, known, accepted, seq, reason = match.groups()
        return int(celsius), int(known), int(accepted), int(seq), reason

    def read_frames(self, timeout=0.35):
        deadline = time.monotonic() + timeout
        while (remaining := deadline - time.monotonic()) > 0:
            if not select.select([self.fd], [], [], remaining)[0]:
                break
            self.rx.extend(os.read(self.fd, 4096))
        frames = []
        while len(self.rx) >= 10:
            length = 10 + self.rx[4]
            if len(self.rx) < length:
                break
            raw = bytes(self.rx[:length])
            del self.rx[:length]
            if crc16(raw[:-2]) != int.from_bytes(raw[-2:], "little"):
                raise AssertionError(f"Invalid wire CRC: {raw.hex(' ')}")
            frames.append(Frame(raw))
        return frames

    def writes(self, timeout=0.35):
        return [f.raw for f in self.read_frames(timeout) if f.func == 0x0C]


def expect(got, want):
    if got != want:
        raise AssertionError(f"Expected {want!r}, got {got!r}")


@contextmanager
def session(mode):
    master, slave = pty.openpty()
    try:
        UART.symlink_to(os.ttyname(slave))
        try:
            env = dict(os.environ, THERMOSTAT_TEST_UNITS=mode)
            with subprocess.Popen([PROGRAM], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
                log = LogCollector(proc.stdout)
                log.start()
                try:
                    if not wait_for(lambda: log.has("READY"), 10, "units test boot"):
                        raise TimeoutError("units test boot")
                    yield Session(master, log)
                except (AssertionError, TimeoutError):
                    print(log.dump_tail(60))
                    raise
                finally:
                    proc.terminate()
                    proc.wait(timeout=5)
                    log.join(timeout=2)
                    COMMAND.unlink(missing_ok=True)
        finally:
            UART.unlink()
    finally:
        os.close(slave)
        os.close(master)


def auto_sam():
    with session("auto") as node:
        expect(node.probe()[:2], (0, 0))
        node.send(0x3B06, (0, 1))
        expect(node.probe()[:2], (1, 1))
        node.send(0x3B06, (0,))  # Too short to contain a flag.
        expect(node.probe()[:2], (1, 1))
        node.send(0x3B06, (0, 0), src=0x44)
        expect(node.probe()[:2], (1, 1))

        node.send(0x400A, ROW)
        expect(node.probe("comfort"), (1, 1, 0, 0, "-"))
        expect(node.writes(), [])
        if not node.log.has("400A write refused: bus is in °C"):
            raise AssertionError("Celsius guard did not reject the whole-degree write")

        node.send(0x3B06, (0, 0), func=0x0C)  # Thermostat's push to its SAM.
        expect(node.probe("comfort"), (0, 1, 1, 1, "-"))
        expect(node.writes(0.6), [COMFORT_WRITE])
        print("PASS SAM unit reply and push, invalid input ignored, Celsius write blocked, Fahrenheit frame accepted")


def passive():
    with session("passive") as node:
        expect(node.probe()[:2], (0, 0))
        node.send(0x3B05, (0, 1), dst=0x93)
        expect(node.probe()[:2], (1, 1))
        node.send(0x3B05, (0,), dst=0x93)
        expect(node.probe()[:2], (1, 1))
        node.send(0x3B05, (0, 0), dst=0x93)
        expect(node.probe("comfort"), (0, 1, 0, 0, "-"))
        expect(node.writes(), [])
        print("PASS passive metric poll read-backs in both units; passive writes refused")


def fixed():
    for mode, metric, expected in (("fixed-f", 1, 0), ("fixed-c", 0, 1)):
        with session(mode) as node:
            node.send(0x3B06, (0, metric))
            node.send(0x3B06, (0, metric), func=0x0C)
            node.send(0x3B05, (0, metric), dst=0x93)
            expect(node.probe()[:2], (expected, 0))
            node.send(0x400A, ROW)
            accept = int(mode == "fixed-f")
            expect(node.probe("comfort"), (expected, 0, accept, accept, "-"))
            expect(node.writes(0.6), [COMFORT_WRITE] if accept else [])
            print(f"PASS {mode} ignores opposite units in replies and writes")


def diagnostic_limit():
    with session("fixed-f") as node:
        expect(node.probe("diagnostic 253"), (0, 0, 0, 0, "VAL"))
        expect(node.writes(), [])
        expect(node.probe("diagnostic 252"), (0, 0, 1, 0, "-"))
        payload = bytes.fromhex("000705") + b"\x2a" * 252
        expect(node.writes(0.6), [build_frame(0x44, 1, 0x93, 1, 0x0C, payload)])
        print("PASS payload limit: 255 bytes sent intact, 256 refused")


def main():
    subprocess.run([ESPHOME, "compile", str(HERE / f"{NAME}.yaml")], check=True)
    auto_sam()
    passive()
    fixed()
    diagnostic_limit()


if __name__ == "__main__":
    main()
