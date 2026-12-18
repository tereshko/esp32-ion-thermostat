#!/usr/bin/env python3
"""Run the production bus component against targeted wire-frame stimuli."""
from pathlib import Path
import os
import pty
import subprocess

from run_host_tests import ESPHOME, LogCollector, wait_for


HERE = Path(__file__).resolve().parent
NAME = "infinitesp-round3-test"
PROGRAM = HERE / ".esphome" / "build" / NAME / ".pioenvs" / NAME / "program"
UART = Path("/tmp/infinitesp-round3-uart")


def main():
    subprocess.run([ESPHOME, "compile", str(HERE / f"{NAME}.yaml")], check=True)
    master, slave = pty.openpty()
    try:
        UART.symlink_to(os.ttyname(slave))
        try:
            with subprocess.Popen([PROGRAM], stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
                log = LogCollector(proc.stdout)
                log.start()
                try:
                    if not wait_for(lambda: log.has("round 3 complete") or proc.poll() is not None,
                                    20, "round 3 integration"):
                        raise TimeoutError("Round 3 host checks did not complete")
                    output = log.snapshot()
                    print("\n".join(output))
                    checks = [line for line in output if "Round3Test" in line and "PASS " in line]
                    if len(checks) != 18 or any("Round3Test" in line and "FAIL " in line for line in output):
                        raise AssertionError(f"Expected 18 passing round 3 checks, found {len(checks)}")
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
    main()
