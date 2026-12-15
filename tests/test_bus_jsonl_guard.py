"""R6 (upstream #60) config guard: bus_jsonl.uart_id must not equal the
bus UART (the uart_id of any infinitesp hub).

Drives the guard where it lives — FINAL_VALIDATE_SCHEMA in
firmware/components/bus_jsonl/__init__.py — with a fake full config on
esphome.final_validate.full_config, the way ESPHome's own final
validation step calls it. The module is loaded by path so the test
needs no ESPHome project layout.

Runs with the real ESPHome package when it is importable (pip install
esphome==2026.10.0, as in .github/workflows/esphome-compile.yml) and
falls back to stdlib-only stubs otherwise, so `python3 -m unittest
test_bus_jsonl_guard` works in CI too. The stubs replicate only the
import-time surface of the esphome modules; the validator logic under
test is the real file either way. End-to-end proof with real IDs and
the real CLI (a bad thermostat.yaml must fail `esphome config`, a
good one must pass) is a manual step, not part of this file — the
validator sees plain `str(uart_id)` values in both modes, and the
ID.__str__ contract (str(ID("bus_uart")) == "bus_uart") is covered by
the real-esphome path using esphome.core.ID.

Run from tests/: python3 -m unittest -v test_bus_jsonl_guard
"""

import contextvars
import importlib.util
import os
import sys
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
BUS_JSONL_INIT = os.path.join(
    REPO, "firmware", "components", "bus_jsonl", "__init__.py"
)


def _install_esphome_stubs():
    """Minimal stand-ins for the esphome modules bus_jsonl/__init__.py
    imports, used only when the real ESPHome package is absent. The
    validator under test touches only cv.Invalid and
    fv.full_config; the rest exists so the module imports."""
    esphome = types.ModuleType("esphome")
    codegen = types.ModuleType("esphome.codegen")
    config_validation = types.ModuleType("esphome.config_validation")
    final_validate = types.ModuleType("esphome.final_validate")
    components = types.ModuleType("esphome.components")
    uart = types.ModuleType("esphome.components.uart")
    const = types.ModuleType("esphome.const")
    core = types.ModuleType("esphome.core")

    class Invalid(Exception):
        def __init__(self, message, path=None):
            super().__init__(message)
            self.msg = message
            self.path = path

    class Schema:
        def __init__(self, schema, **kwargs):
            self.schema = schema

        def extend(self, other):
            return self

    class _Namespace:
        def class_(self, *args, **kwargs):
            return type("DummyComponent", (), {})

    class _EsphomeNamespace:
        def namespace(self, *args, **kwargs):
            return _Namespace()

    codegen.esphome_ns = _EsphomeNamespace()
    codegen.Component = type("Component", (), {})
    config_validation.Schema = Schema
    config_validation.GenerateID = lambda *a, **k: object()
    config_validation.declare_id = lambda cls: cls
    config_validation.use_id = lambda *a, **k: object()
    config_validation.Required = lambda key: key
    config_validation.Invalid = Invalid
    config_validation.COMPONENT_SCHEMA = {}
    final_validate.full_config = contextvars.ContextVar(
        "full_config_stub", default={}
    )
    uart.UART_DEVICE_SCHEMA = {}
    uart.UARTDevice = type("UARTDevice", (), {})
    const.CONF_ID = "id"
    const.CONF_UART_ID = "uart_id"
    core.CORE = types.SimpleNamespace(config={})

    sys.modules["esphome"] = esphome
    sys.modules["esphome.codegen"] = codegen
    sys.modules["esphome.config_validation"] = config_validation
    sys.modules["esphome.final_validate"] = final_validate
    sys.modules["esphome.components"] = components
    sys.modules["esphome.components.uart"] = uart
    sys.modules["esphome.const"] = const
    sys.modules["esphome.core"] = core
    return False


try:
    import esphome  # noqa: F401  (real package present?)
    from esphome.core import ID as _RealID

    _REAL_ESPHOME = True
except ImportError:
    _REAL_ESPHOME = False
    _install_esphome_stubs()
    _RealID = None


def _uart_id(name):
    """A uart_id value as the validator sees it after schema validation:
    a real esphome.core.ID when available, else a stand-in with the same
    str() contract (str(ID("bus_uart")) == "bus_uart")."""
    if _RealID is not None:
        return _RealID(name)

    class _FakeID:
        def __init__(self, id_):
            self.id = id_

        def __str__(self):
            return self.id or ""

    return _FakeID(name)


def _load_bus_jsonl_module():
    spec = importlib.util.spec_from_file_location(
        "bus_jsonl_init_under_test", BUS_JSONL_INIT
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


BUS_JSONL = _load_bus_jsonl_module()


class BusJsonlGuardTest(unittest.TestCase):
    def run_guard(self, bus_jsonl_block, full_config):
        """Run FINAL_VALIDATE_SCHEMA the way ESPHome's final-validation
        step does: full config on the full_config context var, the
        component's own validated block as the argument."""
        fv = BUS_JSONL.fv
        token = fv.full_config.set(full_config)
        try:
            return BUS_JSONL.FINAL_VALIDATE_SCHEMA(bus_jsonl_block)
        finally:
            fv.full_config.reset(token)

    def test_final_validate_schema_present(self):
        self.assertTrue(callable(BUS_JSONL.FINAL_VALIDATE_SCHEMA))

    def test_shared_uart_with_own_hub_raises(self):
        # Reference-config shape with the tap pointed at the bus UART.
        block = {"id": _uart_id("bus_jsonl"), "uart_id": _uart_id("bus_uart"),
                 "infinitesp_id": _uart_id("infinitesp_hub")}
        full = {"infinitesp": [
            {"id": _uart_id("infinitesp_hub"),
             "uart_id": _uart_id("bus_uart")},
        ]}
        with self.assertRaises(BUS_JSONL.cv.Invalid) as ctx:
            self.run_guard(block, full)
        self.assertIn("bus_uart", str(ctx.exception))

    def test_separate_uart_passes(self):
        # The reference config: tap on jsonl_uart (port 2373), hub on
        # bus_uart. Must validate and return the block unchanged.
        block = {"id": _uart_id("bus_jsonl"), "uart_id": _uart_id("jsonl_uart"),
                 "infinitesp_id": _uart_id("infinitesp_hub")}
        full = {"infinitesp": [
            {"id": _uart_id("infinitesp_hub"),
             "uart_id": _uart_id("bus_uart")},
        ]}
        self.assertEqual(self.run_guard(block, full), block)

    def test_shared_uart_with_second_hub_raises(self):
        # MULTI_CONF hubs: sharing the bus UART of ANY hub is fatal, not
        # just of the tap's own infinitesp_id.
        block = {"id": _uart_id("bus_jsonl"), "uart_id": _uart_id("bus2_uart"),
                 "infinitesp_id": _uart_id("hub_one")}
        full = {"infinitesp": [
            {"id": _uart_id("hub_one"), "uart_id": _uart_id("bus_uart")},
            {"id": _uart_id("hub_two"), "uart_id": _uart_id("bus2_uart")},
        ]}
        with self.assertRaises(BUS_JSONL.cv.Invalid):
            self.run_guard(block, full)

    def test_no_infinitesp_block_passes(self):
        # No hub configured (cannot happen post-schema — infinitesp is a
        # DEPENDENCIES entry — but the validator must not crash on it).
        block = {"id": _uart_id("bus_jsonl"), "uart_id": _uart_id("bus_uart"),
                 "infinitesp_id": _uart_id("infinitesp_hub")}
        self.assertEqual(self.run_guard(block, {}), block)

    def test_hub_without_uart_id_passes(self):
        block = {"id": _uart_id("bus_jsonl"), "uart_id": _uart_id("bus_uart"),
                 "infinitesp_id": _uart_id("infinitesp_hub")}
        full = {"infinitesp": [{"id": _uart_id("infinitesp_hub")}]}
        self.assertEqual(self.run_guard(block, full), block)

    def test_bus_jsonl_without_uart_id_passes(self):
        block = {"id": _uart_id("bus_jsonl"),
                 "infinitesp_id": _uart_id("infinitesp_hub")}
        full = {"infinitesp": [
            {"id": _uart_id("infinitesp_hub"),
             "uart_id": _uart_id("bus_uart")},
        ]}
        self.assertEqual(self.run_guard(block, full), block)


if __name__ == "__main__":
    unittest.main()
