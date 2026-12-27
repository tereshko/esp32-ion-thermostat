"""Check the HA warning and exercise the real room tick with the existing hub fixture."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

import yaml

from test_manual_steering_yaml import HERE, ROOT, extract_set_action


class HeatStopYamlTest(unittest.TestCase):
    def test_warning_and_telemetry(self):
        cfg = yaml.load((ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        package = yaml.safe_load((ROOT / "firmware/home-assistant.yaml").read_text(encoding="utf-8"))
        warning, = [a for a in package["automation"] if a["id"] == "hvac_heat_stop_warning"]
        self.assertEqual(warning["triggers"][0]["to"], "on")
        self.assertIn("binary_sensor.korridor_diy_thermostat_heat_stop_warning",
                      warning["triggers"][0]["entity_id"])
        self.assertEqual(warning["actions"][0]["action"], "persistent_notification.create")
        for marker, cadence in [("auto publish_status", "5s"), ("heat_stop_status(", "1s")]:
            tick, = [i for i in cfg["interval"] if marker in i["then"][0].get("lambda", "")]
            self.assertEqual(tick["interval"], cadence)

    def test_wall_mode_blocks_incompatible_calls(self):
        cfg = yaml.load((ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        actions = {n["id"]: extract_set_action(n) for n in cfg["number"]
                   if n.get("id") in ("manual_heat_setpoint", "manual_cool_setpoint")}
        for name, marker in [("steering", "auto publish_status"), ("recovery", "if (!id(steer_recovery_pending)) return;"),
                             ("sync", "for (int a = 0; a < 5; a++)")]:
            actions[name], = [a["lambda"] for i in cfg["interval"] for a in i["then"]
                              if marker in a.get("lambda", "")]
        switch, = [s for s in cfg["switch"] if s.get("id") == "steering_switch"]
        actions["switch_off"] = switch["turn_off_action"][0]["lambda"]
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            for name, body in actions.items():
                (build / f"{name}.inc").write_text(body.replace("id(infinitesp_hub).", "id(infinitesp_hub)->"),
                                                  encoding="utf-8")
            program = build / "heat-stop.exe"
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-I", str(ROOT / "tests"),
                            "-I", str(ROOT / "firmware/components/infinitesp"), "-I", str(build),
                            str(HERE / "heat_stop_harness.cpp"), str(ROOT / "tests/test_main.cpp"),
                            "-o", str(program)], check=True)
            subprocess.run([str(program)], check=True)
