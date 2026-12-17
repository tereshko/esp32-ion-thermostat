#!/usr/bin/env python3
"""Drive production loop scheduling with simultaneous poll deadlines over PTY."""
from pathlib import Path
import os
import pty
import re
import select
import subprocess
import time

from run_host_tests import ESPHOME, LogCollector, build_frame


HERE = Path(__file__).resolve().parent
NAME = "infinitesp-scheduler-test"
PROGRAM = HERE / ".esphome" / "build" / NAME / ".pioenvs" / NAME / "program"
UART = Path("/tmp/infinitesp-scheduler-uart")


def read_frame(dst, src, reg):
    return build_frame(dst, 1, src, 1, 0x0B, bytes((0, reg >> 8, reg & 0xFF)))


def assert_schedule(log, raw):
    # First, a queued write wins ahead of the simultaneous slow polls.
    # Then each due sender gets one distinct pass, and a final pass sends nothing.
    expected_steps = [
        ("sam", "0", "1"), ("sam", "1", "1"), ("sam", "2", "1"),
        ("sam", "3", "1"), ("sam", "4", "1"), ("sam", "5", "0"),
        ("passive", "0", "1"), ("passive", "1", "1"),
        ("passive", "2", "1"), ("passive", "3", "0"),
    ]
    steps = re.findall(r"STEP (\w+) (\d+) TX (\d+)", "\n".join(log.snapshot()))
    if steps != expected_steps:
        raise AssertionError(f"Expected one sender per eligible pass, got {steps!r}")

    frames = [
        build_frame(0x20, 1, 0x92, 1, 0x0C, bytes.fromhex("00070501")),
        read_frame(0x20, 0x92, 0x400A),  # Thermostat slow poll
        read_frame(0x56, 0x92, 0x0304),  # ODU slow poll
        read_frame(0x56, 0x93, 0x0301),  # Discovery
        read_frame(0x44, 0x93, 0x0606),  # Diagnostic mailbox
        read_frame(0x56, 0x93, 0x0301),  # Discovery beats units in passive mode
        read_frame(0x20, 0x93, 0x3B05),  # Metric-units poll
        read_frame(0x44, 0x93, 0x0606),  # Diagnostic remains queued
    ]
    if raw != b"".join(frames):
        raise AssertionError(f"Unexpected wire frames: {raw.hex(' ')}")
    print("PASS one eligible sender per loop; verified scheduler priority and all eight PTY frames")


def run():
    subprocess.run([ESPHOME, "compile", str(HERE / f"{NAME}.yaml")], check=True)
    master, slave = pty.openpty()
    try:
        UART.symlink_to(os.ttyname(slave))
        try:
            with subprocess.Popen([PROGRAM], stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
                log = LogCollector(proc.stdout)
                log.start()
                try:
                    raw = bytearray()
                    until = time.monotonic() + 20
                    while time.monotonic() < until:
                        if select.select([master], [], [], 0.1)[0]:
                            raw.extend(os.read(master, 4096))
                        elif log.has("scheduler test complete"):
                            break
                        if proc.poll() is not None:
                            raise AssertionError(f"Host process exited with {proc.returncode}")
                    else:
                        raise TimeoutError("Timed out waiting for the scheduler scenario")
                    assert_schedule(log, raw)
                except (AssertionError, TimeoutError):
                    print(log.dump_tail(60))
                    raise
                finally:
                    proc.terminate()
                    proc.wait(timeout=5)
                    log.join(timeout=2)
        finally:
            UART.unlink()
    finally:
        os.close(slave)
        os.close(master)


if __name__ == "__main__":
    run()
