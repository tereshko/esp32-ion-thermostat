"""Compile the production manual number actions, readback sync and steering tick."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

import yaml

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def extract_set_action(number):
    """Return the C++ body of a manual number's set_action.

    The old shape was a single lambda. Build 57 numbers use an
    if/then/else (reject with a log + publish, re-set the kept
    value to flash, accept with a direct write + publish): the
    guard condition and the first lambda of each branch are
    composed into one if/else. The delay + number.set re-set is
    a flash repair the harness has no flash for, so it is
    skipped — the harness Number keeps its state in memory.
    """
    first = number["set_action"][0]
    if "lambda" in first:
        return first["lambda"]
    branch = first["if"]
    cond = branch["condition"]["lambda"].strip()
    assert cond.startswith("return ") and cond.endswith(";"), cond
    expr = cond[len("return "):-1].strip()
    then_lambda = next(a["lambda"] for a in branch["then"] if "lambda" in a)
    else_lambda = next(a["lambda"] for a in branch.get("else", []) if "lambda" in a)
    return f"if ({expr}) {{\n{then_lambda}\n}} else {{\n{else_lambda}\n}}"


class SteeringYamlTest(unittest.TestCase):
    def test_manual_inputs_survive_steering_and_readback(self):
        cfg = yaml.load((ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        actions = {}
        for name in ("manual_heat_setpoint", "manual_cool_setpoint"):
            number, = [n for n in cfg["number"] if n.get("id") == name]
            self.assertEqual(number["restore_value"], "true")
            actions[name] = extract_set_action(number)
        for label, marker in (("steering", "auto publish_status"),
                              ("recovery", "if (!id(steer_recovery_pending)) return;"),
                              ("sync", "for (int a = 0; a < 5; a++)")):
            actions[label], = [a["lambda"] for i in cfg["interval"] for a in i["then"]
                               if marker in a.get("lambda", "")]
        steering_switch, = [switch for switch in cfg["switch"] if switch.get("id") == "steering_switch"]
        actions["switch_off"] = steering_switch["turn_off_action"][0]["lambda"]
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
