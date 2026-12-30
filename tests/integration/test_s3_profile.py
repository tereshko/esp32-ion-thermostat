"""Ensure the flash kit contains one shared thermostat configuration."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile

import yaml

ROOT = Path(__file__).resolve().parents[2]


class S3ProfileTest(unittest.TestCase):
    def test_packaged_s3_and_classic_share_ion_wiring(self):
        with tempfile.TemporaryDirectory() as tmp:
            kit = Path(tmp) / "node.zip"
            subprocess.run([sys.executable, str(ROOT / "tools/package_node.py"), str(kit)], check=True)
            with ZipFile(kit) as source:
                self.assertNotIn("secrets.yaml", source.namelist())
                base = yaml.load(source.read("thermostat.yaml"), Loader=yaml.BaseLoader)
                s3 = yaml.load(source.read("thermostat-s3.yaml"), Loader=yaml.BaseLoader)
                self.assertEqual(s3["packages"]["thermostat"], "thermostat.yaml")
                self.assertEqual(base["esp32"]["board"], "esp32dev")
                self.assertEqual(s3["esp32"]["board"], "esp32-s3-devkitc-1")
                self.assertEqual(s3["psram"]["ignore_not_found"], "false")
                self.assertNotIn("uart", s3)
                self.assertEqual(base["uart"]["tx_pin"], "GPIO17")
                self.assertEqual(base["uart"]["rx_pin"], "GPIO16")
                self.assertEqual(base["uart"]["baud_rate"], "38400")
                self.assertIn("thermostat-s3.yaml", source.read("КАК-ПРОШИТЬ.txt").decode())
