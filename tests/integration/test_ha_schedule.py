"""Run the production period script against a simulated thermostat.

Jinja renders Home Assistant's templates. This harness drives only the action
types used by hvac_apply_period and models number.set_value and wall read-back.
"""
from pathlib import Path
import unittest

from jinja2 import StrictUndefined
from jinja2.nativetypes import NativeEnvironment
import yaml


ROOT = Path(__file__).resolve().parents[2]
HEAT = "number.diy_thermostat_manual_heat_setpoint"
COOL = "number.diy_thermostat_manual_cool_setpoint"


class Wall:
    def __init__(self, heat, cool, helpers, refuse=()):
        self.values = {HEAT: heat, COOL: cool}
        self.helpers = helpers
        self.refuse = set(refuse)
        self.commands = []
        self.clock = 0
        self.last_write = None

    def state(self, name):
        value = self.values.get(name, self.helpers.get(name, "unavailable"))
        return str(value)

    def set_number(self, entity, value):
        if entity not in self.values:
            raise ValueError(f"Unexpected entity {entity}")
        candidate = dict(self.values, **{entity: value})
        allowed = (
            entity not in self.refuse
            and (self.last_write is None or self.clock - self.last_write >= 10)
            and candidate[COOL] - candidate[HEAT] >= 3
        )
        self.commands.append((self.clock, entity, value, allowed))
        if allowed and self.values[entity] != value:
            self.values = candidate
            self.last_write = self.clock


class PeriodScript:
    def __init__(self, wall, period):
        self.wall = wall
        self.variables = {"period": period}
        self.env = NativeEnvironment(undefined=StrictUndefined)
        self.env.globals["states"] = wall.state

    def render(self, expression):
        return self.env.from_string(expression).render(self.variables)

    def run(self, steps):
        for step in steps:
            if "variables" in step:
                for name, template in step["variables"].items():
                    self.variables[name] = self.render(template)
            elif step.get("condition") == "template":
                if not self.render(step["value_template"]):
                    return
            elif "choose" in step:
                for branch in step["choose"]:
                    if self.render(branch["conditions"]):
                        self.run(branch["sequence"])
                        break
                else:
                    self.run(step.get("default", []))
            elif "delay" in step:
                hours, minutes, seconds = map(int, step["delay"].split(":"))
                self.wall.clock += hours * 3600 + minutes * 60 + seconds
            elif step.get("action") == "number.set_value":
                self.wall.set_number(step["target"]["entity_id"], self.render(step["data"]["value"]))
            else:
                raise ValueError(f"Unsupported action: {step}")


class ScheduleTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        package = yaml.safe_load((ROOT / "firmware/home-assistant.yaml").read_text(encoding="utf-8"))
        cls.sequence = package["script"]["hvac_apply_period"]["sequence"]

    def apply_period(self, wall, period):
        PeriodScript(wall, period).run(self.sequence)

    @staticmethod
    def helpers(period, heat, cool):
        return {
            f"input_number.hvac_{period}_heat": heat,
            f"input_number.hvac_{period}_cool": cool,
        }

    def test_each_period_uses_its_own_helpers(self):
        pairs = {"day": (70, 75), "evening": (69, 76), "night": (66, 78), "vacation": (45, 82)}
        helpers = {}
        for period, (heat, cool) in pairs.items():
            helpers.update(self.helpers(period, heat, cool))
        for period, (heat, cool) in pairs.items():
            with self.subTest(period=period):
                wall = Wall(72, 83, helpers)
                self.apply_period(wall, period)
                self.assertEqual(wall.values, {HEAT: heat, COOL: cool})

    def test_raise_pair_cool_first(self):
        wall = Wall(68, 72, self.helpers("day", 73, 76))
        self.apply_period(wall, "day")
        self.assertEqual(wall.commands, [(0, COOL, 76, True), (11, HEAT, 73, True)])

    def test_lower_pair_heat_first(self):
        wall = Wall(74, 80, self.helpers("evening", 68, 71))
        self.apply_period(wall, "evening")
        self.assertEqual(wall.commands, [(0, HEAT, 68, True), (11, COOL, 71, True)])

    def test_exact_three_degree_boundary_allows_heat_first(self):
        wall = Wall(67, 73, self.helpers("night", 70, 77))
        self.apply_period(wall, "night")
        self.assertEqual(wall.commands, [(0, HEAT, 70, True), (11, COOL, 77, True)])

    def test_missing_invalid_or_unknown_period_does_not_write(self):
        for period, helpers in [
            ("unknown", self.helpers("day", 70, 75)),
            ("day", {"input_number.hvac_day_heat": 70}),
            ("night", self.helpers("night", "unknown", 79)),
        ]:
            with self.subTest(period=period, helpers=helpers):
                wall = Wall(70, 78, helpers)
                self.apply_period(wall, period)
                self.assertEqual(wall.commands, [])

    def test_second_write_refusal_keeps_safe_pair_until_reapplication(self):
        # Home Assistant's service returns even when the wall declines a write.
        wall = Wall(74, 80, self.helpers("night", 68, 72), refuse={COOL})
        self.apply_period(wall, "night")
        self.assertEqual(wall.commands, [(0, HEAT, 68, True), (11, COOL, 72, False)])
        self.assertEqual(wall.values, {HEAT: 68, COOL: 80})

        wall.refuse.clear()
        wall.clock += 60  # The next application is outside the rate-limit window.
        self.apply_period(wall, "night")
        self.assertEqual(wall.values, {HEAT: 68, COOL: 72})

    def test_cool_first_refusal_does_not_let_heat_cross_the_deadband(self):
        wall = Wall(68, 72, self.helpers("day", 73, 76), refuse={COOL})
        self.apply_period(wall, "day")
        self.assertEqual(wall.commands, [(0, COOL, 76, False), (11, HEAT, 73, False)])
        self.assertEqual(wall.values, {HEAT: 68, COOL: 72})
