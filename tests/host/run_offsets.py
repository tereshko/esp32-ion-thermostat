#!/usr/bin/env python3
"""Run the production offset entities and boot repair on ESPHome's host backend."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

import yaml

from run_host_tests import ESPHOME, LogCollector, wait_for


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
NAME = "infinitesp-offset-test"
OFFSET_IDS = {"nursery_on_offset", "nursery_off_offset"}
DEFAULTS = (0.7, 0.3)

HOST_CONFIG = """
esphome:
  name: infinitesp-offset-test
  on_boot:
    - priority: -105
      then:
        - lambda: |-
            ESP_LOGI("OffsetTest", "BEFORE %.3f %.3f",
                     id(nursery_on_offset).state, id(nursery_off_offset).state);
    - priority: -120
      then:
        - lambda: |-
            const char *seed = std::getenv("THERMOSTAT_TEST_SEED");
            if (seed != nullptr) {
              float on, off;
              if (std::sscanf(seed, "%f %f", &on, &off) == 2) {
                auto on_pref = id(nursery_on_offset).make_entity_preference<float>();
                auto off_pref = id(nursery_off_offset).make_entity_preference<float>();
                if (!on_pref.save(&on) || !off_pref.save(&off))
                  ESP_LOGE("OffsetTest", "seed save failed");
              }
            }
            const char *command = std::getenv("THERMOSTAT_TEST_SET");
            if (command != nullptr) {
              char entity;
              float value;
              if (std::sscanf(command, "%c %f", &entity, &value) == 2) {
                auto *number = entity == 'n' ? id(nursery_on_offset) : id(nursery_off_offset);
                auto call = number->make_call();
                call.set_value(value);
                call.perform();
              }
            }
        - delay: 200ms
        - lambda: |-
            if (!esphome::global_preferences->sync())
              ESP_LOGE("OffsetTest", "preferences sync failed");
            ESP_LOGI("OffsetTest", "AFTER %.3f %.3f",
                     id(nursery_on_offset).state, id(nursery_off_offset).state);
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
        if "id" in mapping(node) and mapping(node)["id"].value in OFFSET_IDS
    ]
    if len(numbers) != len(OFFSET_IDS):
        raise ValueError("Expected exactly the two production offset entities")
    repair, = [
        node for node in mapping(source["esphome"])["on_boot"].value
        if OFFSET_IDS.issubset(set(re.findall(r"nursery_\w+_offset", yaml.serialize(node))))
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
            if not wait_for(lambda: log.has("AFTER ") or proc.poll() is not None, 10, "offset boot"):
                raise TimeoutError("Offset boot did not complete")
            output = "\n".join(log.snapshot())
            before, = re.findall(r"BEFORE (\S+) (\S+)", output)
            after, = re.findall(r"AFTER (\S+) (\S+)", output)
            if "seed save failed" in output or "preferences sync failed" in output:
                raise AssertionError(output)
            return before, tuple(map(float, after)), "restored offsets" in output
        except (TimeoutError, AssertionError, ValueError):
            print(log.dump_tail(50))
            raise
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            log.join(timeout=2)


def check_recovery(program, root):
    for label, seed, expected in (
        ("equal", "0.5 0.5", ("0.500", "0.500")),
        ("inverted", "0.2 0.8", ("0.200", "0.800")),
        ("NaN on", "nan 0.4", ("nan", "0.400")),
        ("NaN off", "0.9 nan", ("0.900", "nan")),
        ("both NaN", "nan nan", ("nan", "nan")),
    ):
        prefs = root / label
        boot(program, prefs, seed=seed)
        before, after, repaired = boot(program, prefs)
        if before != expected or after != DEFAULTS or not repaired:
            raise AssertionError(f"{label}: expected repair from {expected}, got {before}, {after}, {repaired}")
        if boot(program, prefs) != (("0.700", "0.300"), DEFAULTS, False):
            raise AssertionError(f"{label}: repaired defaults did not survive a second boot")
        print(f"PASS {label}: corrected on boot and persisted")


def check_controls(program, root):
    boot(program, root, seed="1.5 1.0")
    if boot(program, root) != (("1.500", "1.000"), (1.5, 1.0), False):
        raise AssertionError("Valid restored offsets were overwritten")
    print("PASS valid restored offsets preserved")

    for label, command, expected in (
        ("reject equal on", "n 1.0", (1.5, 1.0)),
        ("reject equal off", "f 0.7", (0.7, 0.3)),
        ("reject inverted on", "n 0.2", (0.7, 0.3)),
        ("reject inverted off", "f 0.9", (0.7, 0.3)),
        ("accept on", "n 0.9", (0.9, 0.3)),
        ("accept off", "f 0.6", (0.7, 0.6)),
    ):
        prefs = root / label
        if command == "n 1.0":
            boot(program, prefs, seed="1.5 1.0")
        _, after, _ = boot(program, prefs, command=command)
        before, after_restart, repaired = boot(program, prefs)
        persisted = tuple(map(float, before))
        if after != expected or persisted != expected or after_restart != expected or repaired:
            raise AssertionError(f"{label}: expected {expected}, got {after}, {persisted}, {after_restart}")
        print(f"PASS {label}: display and saved preferences agree")


def main():
    with tempfile.TemporaryDirectory(prefix="infinitesp-offset-") as directory:
        root = Path(directory)
        config = root / f"{NAME}.yaml"
        config.write_text(config_text(), encoding="utf-8")
        subprocess.run([ESPHOME, "compile", str(config)], check=True)
        program = root / ".esphome" / "build" / NAME / ".pioenvs" / NAME / "program"
        check_recovery(program, root / "recovery")
        check_controls(program, root / "controls")


if __name__ == "__main__":
    main()
