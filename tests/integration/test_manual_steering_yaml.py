"""Compile the production manual number actions, readback sync and steering tick."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

import yaml

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


class SteeringYamlTest(unittest.TestCase):
    def test_manual_inputs_survive_steering_and_readback(self):
        cfg = yaml.load((ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        actions = {}
        for name in ("manual_heat_setpoint", "manual_cool_setpoint"):
            number, = [n for n in cfg["number"] if n.get("id") == name]
            self.assertEqual(number["restore_value"], "true")
            actions[name] = number["set_action"][0]["lambda"]
        for label, marker in (("steering", 'const char *TAG = "steering";'),
                              ("sync", "for (int a = 0; a < 5; a++)")):
            actions[label], = [a["lambda"] for i in cfg["interval"] for a in i["then"]
                               if marker in a.get("lambda", "")]
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            for label, body in actions.items():
                (build / f"{label}.inc").write_text(
                    body.replace("id(infinitesp_hub).", "id(infinitesp_hub)->"), encoding="utf-8")
            program = build / "manual-steering.exe"
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra",
                            "-I", str(ROOT / "tests"), "-I", str(ROOT / "firmware/components/infinitesp"),
                            "-I", str(build), str(HERE / "manual_steering_harness.cpp"),
                            str(ROOT / "tests/test_main.cpp"), "-o", str(program)], check=True)
            subprocess.run([str(program)], check=True)
