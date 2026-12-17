"""Build the real heartbeat setter and dead-man tick together."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

import yaml


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


class DeadmanYamlTest(unittest.TestCase):
    def test_deadman_automation(self):
        config = yaml.load(
            (ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"),
            Loader=yaml.BaseLoader,
        )
        heartbeat, = [n for n in config["number"] if n.get("id") == "ha_heartbeat"]
        heartbeat_action, = heartbeat["set_action"]
        deadman_tick, = [
            action["lambda"]
            for interval in config["interval"]
            for action in interval["then"]
            if 'const char *TAG = "deadman";' in action.get("lambda", "")
        ]
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            for name, body in (("heartbeat", heartbeat_action["lambda"]), ("deadman", deadman_tick)):
                # ESPHome replaces component member access with pointer access.
                (build / f"{name}.inc").write_text(
                    body.replace("id(infinitesp_hub).", "id(infinitesp_hub)->"), encoding="utf-8",
                )
            program = build / "deadman.exe"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra",
                "-I", str(ROOT / "tests"),
                "-I", str(ROOT / "firmware/components/infinitesp"), "-I", str(build),
                str(HERE / "deadman_harness.cpp"), str(ROOT / "tests/test_main.cpp"),
                "-o", str(program),
            ], check=True)
            subprocess.run([str(program)], check=True)
