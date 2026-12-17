"""Compile and run the real ESPHome circulation lambda with a simulated wall."""
import os
from pathlib import Path
import subprocess
import tempfile
import textwrap
import unittest

import yaml


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def circulation_lambda():
    config = yaml.load(
        (ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"),
        Loader=yaml.BaseLoader,
    )
    bodies = [
        item["lambda"]
        for interval in config["interval"]
        for item in interval["then"]
        if "lambda" in item and 'const char *TAG = "fan_circ";' in item["lambda"]
    ]
    if len(bodies) != 1:
        raise ValueError(f"Expected one fan_circ lambda, found {len(bodies)}")
    # ESPHome code generation expands member access on a component id to ->.
    return textwrap.dedent(bodies[0]).replace("id(infinitesp_hub).", "id(infinitesp_hub)->")


class CirculationYamlTest(unittest.TestCase):
    def test_production_circulation_lambda(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            (build / "circulation_lambda.inc").write_text(circulation_lambda(), encoding="utf-8")
            program = build / "circulation.exe"
            subprocess.run([
                os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra",
                "-I", str(ROOT / "tests"),
                "-I", str(ROOT / "firmware/components/infinitesp"),
                "-I", str(build), str(HERE / "circulation_harness.cpp"),
                str(ROOT / "tests/test_main.cpp"), "-o", str(program),
            ], check=True)
            subprocess.run([str(program)], check=True)
