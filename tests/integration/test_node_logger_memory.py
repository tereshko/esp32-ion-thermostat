from pathlib import Path
import unittest

import yaml

ROOT = Path(__file__).resolve().parents[2]


class NodeLoggerMemoryTest(unittest.TestCase):
    def test_logger_budget_and_nas_stream(self):
        config = yaml.load((ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        self.assertEqual(config["logger"]["level"], "INFO")
        self.assertEqual(config["api"]["max_connections"], "3")
        self.assertEqual(config["api"]["max_send_queue"], "4")
        self.assertEqual(config["esp32"]["framework"]["sdkconfig_options"]["CONFIG_LWIP_TCP_SND_BUF_DEFAULT"], "2880")
        stream = next(server for server in config["uart_tcp_server"] if server["id"] == "jsonl_uart")
        self.assertEqual(stream["port"], "2373")
        self.assertEqual(stream["max_clients"], "2")
        self.assertEqual(config["bus_jsonl"]["uart_id"], "jsonl_uart")

    def test_no_dump_log_button_or_ram_ring(self):
        for name in ("firmware/thermostat.yaml", "home-assistant/ha-dashboard-mushroom.yaml"):
            content = (ROOT / name).read_text(encoding="utf-8").lower()
            self.assertNotIn("dump_log", content)
            self.assertNotIn("dump log", content)
        hub = ROOT / "firmware/components/infinitesp"
        self.assertNotIn("log_ring_", (hub / "infinitesp.h").read_text(encoding="utf-8"))
        self.assertNotIn("request_log_listener", (hub / "__init__.py").read_text(encoding="utf-8"))
