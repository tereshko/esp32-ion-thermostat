#!/usr/bin/env python3
"""Run the production threshold entities and boot repair on ESPHome's host backend."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

import yaml

from run_host_tests import ESPHOME, LogCollector, wait_for


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
NAME = "infinitesp-threshold-test"
THRESHOLD_IDS = {"room_target", "nursery_heat_on_f", "nursery_heat_off_f"}
DEFAULTS = (72, 71.4, 71.8)

HOST_CONFIG = """
esphome:
  name: infinitesp-threshold-test
  on_boot:
    - priority: -105
      then:
        - lambda: |-
            ESP_LOGI("ThresholdTest", "BEFORE %.3f %.3f %.3f",
                     id(room_target).state, id(nursery_heat_on_f).state, id(nursery_heat_off_f).state);
    - priority: -120
      then:
        - lambda: |-
            const char *seed = std::getenv("THERMOSTAT_TEST_SEED");
            if (seed != nullptr) {
              float target, on, off;
              if (std::sscanf(seed, "%f %f %f", &target, &on, &off) == 3) {
                auto target_pref = id(room_target).make_entity_preference<float>();
                auto on_pref = id(nursery_heat_on_f).make_entity_preference<float>();
                auto off_pref = id(nursery_heat_off_f).make_entity_preference<float>();
                if (!target_pref.save(&target) || !on_pref.save(&on) || !off_pref.save(&off))
                  ESP_LOGE("ThresholdTest", "seed save failed");
              }
            }
            const char *command = std::getenv("THERMOSTAT_TEST_SET");
            if (command != nullptr) {
              char entity;
              float value;
              if (std::sscanf(command, "%c %f", &entity, &value) == 2) {
                auto *number = entity == 't' ? id(room_target)
                               : entity == 'n' ? id(nursery_heat_on_f)
                                               : id(nursery_heat_off_f);
                auto call = number->make_call();
                call.set_value(value);
                call.perform();
              }
            }
        - delay: 200ms
        - lambda: |-
            if (!esphome::global_preferences->sync())
              ESP_LOGE("ThresholdTest", "preferences sync failed");
            ESP_LOGI("ThresholdTest", "AFTER %.3f %.3f %.3f",
                     id(room_target).state, id(nursery_heat_on_f).state, id(nursery_heat_off_f).state);
host:
  mac_address: "00:11:22:33:44:57"
logger:
  level: INFO
"""


def mapping(node):
    return {key.value: value for key, value in node.value}


def config_text():
    # Copy YAML nodes so ESPHome tags such as !lambda survive the extraction.
    source = mapping(yaml.compose((ROOT / "firmware/thermostat.yaml").read_text(encoding="utf-8")))
    numbers = [
        node for node in source["number"].value
        if "id" in mapping(node) and mapping(node)["id"].value in THRESHOLD_IDS
    ]
    if len(numbers) != len(THRESHOLD_IDS):
        raise ValueError("Expected exactly the three production threshold entities")
    repair, = [
        node for node in mapping(source["esphome"])["on_boot"].value
        if all(i in yaml.serialize(node) for i in THRESHOLD_IDS)
    ]

    host = yaml.compose(HOST_CONFIG)
    mapping(mapping(host)["esphome"])["on_boot"].value.append(repair)
    host.value.append((
        yaml.ScalarNode("tag:yaml.org,2002:str", "number"),
        yaml.SequenceNode("tag:yaml.org,2002:seq", numbers),
    ))
    return yaml.serialize(host)


def boot(program, prefdir, *, seed=None, command=None):
    env = os.environ.copy()
    env["ESPHOME_PREFDIR"] = str(prefdir)
    for key, value in (("THERMOSTAT_TEST_SEED", seed), ("THERMOSTAT_TEST_SET", command)):
        env.pop(key, None)
        if value is not None:
            env[key] = value
    with subprocess.Popen([program], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as proc:
        log = LogCollector(proc.stdout)
        log.start()
        try:
            if not wait_for(lambda: log.has("AFTER ") or proc.poll() is not None, 10, "threshold boot"):
                raise TimeoutError("Threshold boot did not complete")
            output = "\n".join(log.snapshot())
            before, = re.findall(r"BEFORE (\S+) (\S+) (\S+)", output)
            after, = re.findall(r"AFTER (\S+) (\S+) (\S+)", output)
            if "seed save failed" in output or "preferences sync failed" in output:
                raise AssertionError(output)
            return before, tuple(map(float, after)), "restored thresholds" in output
        except (TimeoutError, AssertionError, ValueError):
            print(log.dump_tail(50))
            raise
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            log.join(timeout=2)


def check_recovery(program, root):
    for label, seed, expected in (
        ("equal", "72 71.8 71.8", ("72.000", "71.800", "71.800")),
        ("inverted", "72 71.9 71.5", ("72.000", "71.900", "71.500")),
        ("target below off", "71.0 71.4 71.8", ("71.000", "71.400", "71.800")),
        ("NaN target", "nan 71.4 71.8", ("nan", "71.400", "71.800")),
        ("NaN on", "72 nan 71.8", ("72.000", "nan", "71.800")),
        ("NaN off", "72 71.4 nan", ("72.000", "71.400", "nan")),
        ("all NaN", "nan nan nan", ("nan", "nan", "nan")),
    ):
        prefs = root / label
        boot(program, prefs, seed=seed)
        before, after, repaired = boot(program, prefs)
        if before != expected or after != DEFAULTS or not repaired:
            raise AssertionError(f"{label}: expected repair from {expected}, got {before}, {after}, {repaired}")
        if boot(program, prefs) != (("72.000", "71.400", "71.800"), DEFAULTS, False):
            raise AssertionError(f"{label}: repaired defaults did not survive a second boot")
        print(f"PASS {label}: corrected on boot and persisted")


def check_controls(program, root):
    boot(program, root, seed="72 71.4 71.8")
    if boot(program, root) != (("72.000", "71.400", "71.800"), DEFAULTS, False):
        raise AssertionError("Valid restored thresholds were overwritten")
    print("PASS valid restored thresholds preserved")

    for label, command, expected in (
        ("reject on == off", "n 71.8", (72, 71.4, 71.8)),
        ("reject on above off", "n 72.5", (72, 71.4, 71.8)),
        ("reject off == on", "f 71.4", (72, 71.4, 71.8)),
        ("reject off above target", "f 72.5", (72, 71.4, 71.8)),
        ("reject target below off", "t 71.0", (72, 71.4, 71.8)),
        ("accept on", "n 71.0", (72, 71.0, 71.8)),
        ("accept off", "f 72.0", (72, 71.4, 72.0)),
        ("accept target", "t 73", (73, 71.4, 71.8)),
    ):
        prefs = root / label
        _, after, _ = boot(program, prefs, command=command)
        before, after_restart, repaired = boot(program, prefs)
        persisted = tuple(map(float, before))
        if after != expected or persisted != expected or after_restart != expected or repaired:
            raise AssertionError(f"{label}: expected {expected}, got {after}, {persisted}, {after_restart}")
        print(f"PASS {label}: display and saved preferences agree")


def main():
    with tempfile.TemporaryDirectory(prefix="infinitesp-threshold-") as directory:
        root = Path(directory)
        config = root / f"{NAME}.yaml"
        config.write_text(config_text(), encoding="utf-8")
        subprocess.run([ESPHOME, "compile", str(config)], check=True)
        program = root / ".esphome" / "build" / NAME / ".pioenvs" / NAME / "program"
        check_recovery(program, root / "recovery")
        check_controls(program, root / "controls")


if __name__ == "__main__":
    main()
