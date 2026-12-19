#!/usr/bin/env python3
"""Run the production threshold entities and boot repair on ESPHome's host backend."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile

import yaml

from run_host_tests import ESPHOME, LogCollector, wait_for


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
NAME = "infinitesp-threshold-test"
ROOM_IDS = {"room_target", "room_heat_on_f", "room_heat_off_f"}
ION_IDS = {"ion_heat_on_f", "ion_heat_off_f", "ion_idle_cool_f", "ion_call_cool_f"}
THRESHOLD_IDS = ROOM_IDS | ION_IDS
DEFAULTS = (72, 71.4, 71.6, 76, 68)

HOST_CONFIG = """
esphome:
  name: infinitesp-threshold-test
  includes: [infinitesp_core.h]
  on_boot:
    - priority: -105
      then:
        - lambda: |-
            ESP_LOGI("ThresholdTest", "BEFORE %.3f %.3f %.3f %.3f %.3f",
                     id(room_target).state, id(room_heat_on_f).state, id(room_heat_off_f).state,
                     id(ion_heat_on_f).state, id(ion_heat_off_f).state);
    - priority: -120
      then:
        - lambda: |-
            const char *seed = std::getenv("THERMOSTAT_TEST_SEED");
            if (seed != nullptr) {
              float target, on, off, ion_on, ion_off;
              if (std::sscanf(seed, "%f %f %f %f %f", &target, &on, &off, &ion_on, &ion_off) == 5) {
                auto target_pref = id(room_target).make_entity_preference<float>();
                auto on_pref = id(room_heat_on_f).make_entity_preference<float>();
                auto off_pref = id(room_heat_off_f).make_entity_preference<float>();
                auto ion_on_pref = id(ion_heat_on_f).make_entity_preference<float>();
                auto ion_off_pref = id(ion_heat_off_f).make_entity_preference<float>();
                if (!target_pref.save(&target) || !on_pref.save(&on) || !off_pref.save(&off) ||
                    !ion_on_pref.save(&ion_on) || !ion_off_pref.save(&ion_off))
                  ESP_LOGE("ThresholdTest", "seed save failed");
              }
            }
            const char *command = std::getenv("THERMOSTAT_TEST_SET");
            if (command != nullptr) {
              char entity;
              float value;
              if (std::sscanf(command, "%c %f", &entity, &value) == 2) {
                auto *number = entity == 't' ? id(room_target)
                               : entity == 'n' ? id(room_heat_on_f)
                               : entity == 'f' ? id(room_heat_off_f)
                               : entity == 'i' ? id(ion_heat_on_f) : entity == 'j' ? id(ion_heat_off_f)
                               : entity == 'c' ? id(ion_idle_cool_f) : id(ion_call_cool_f);
                auto call = number->make_call();
                call.set_value(value);
                call.perform();
              }
            }
        - delay: 200ms
        - lambda: |-
            if (!esphome::global_preferences->sync())
              ESP_LOGE("ThresholdTest", "preferences sync failed");
            ESP_LOGI("ThresholdTest", "AFTER %.3f %.3f %.3f %.3f %.3f",
                     id(room_target).state, id(room_heat_on_f).state, id(room_heat_off_f).state,
                     id(ion_heat_on_f).state, id(ion_heat_off_f).state);
            ESP_LOGI("ThresholdTest", "EXTRA %.3f %.3f", id(ion_idle_cool_f).state, id(ion_call_cool_f).state);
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
        raise ValueError("Expected seven production steering entities")
    repairs = [
        node for node in mapping(source["esphome"])["on_boot"].value
        if any(all(i in yaml.serialize(node) for i in ids) for ids in (ROOM_IDS, ION_IDS))
    ]
    if len(repairs) != 2:
        raise ValueError("Expected both production preference repairs")

    host = yaml.compose(HOST_CONFIG)
    mapping(mapping(host)["esphome"])["on_boot"].value.extend(repairs)
    host.value.append((
        yaml.ScalarNode("tag:yaml.org,2002:str", "number"),
        yaml.SequenceNode("tag:yaml.org,2002:seq", numbers),
    ))
    return yaml.serialize(host)


def boot(program, prefdir, *, seed=None, command=None, extra=None):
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
            if not wait_for(lambda: log.has("EXTRA ") or proc.poll() is not None, 10, "threshold boot"):
                raise TimeoutError("Threshold boot did not complete")
            output = "\n".join(log.snapshot())
            before, = re.findall(r"BEFORE (\S+) (\S+) (\S+) (\S+) (\S+)", output)
            after, = re.findall(r"AFTER (\S+) (\S+) (\S+) (\S+) (\S+)", output)
            if extra is not None:
                values, = re.findall(r"EXTRA (\S+) (\S+)", output)
                assert tuple(map(float, values)) == extra, output
            if "seed save failed" in output or "preferences sync failed" in output:
                raise AssertionError(output)
            return before, tuple(map(float, after)), ("restored thresholds" in output or "restored Ion heat settings" in output)
        except (TimeoutError, AssertionError, ValueError):
            print(log.dump_tail(50))
            raise
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            log.join(timeout=2)


def check_recovery(program, root):
    for label, seed, expected in (
        ("equal", "72 71.6 71.6 76 68", DEFAULTS),
        ("inverted", "72 71.8 71.5 76 68", DEFAULTS),
        ("target below range", "59 71.4 71.6 76 68", DEFAULTS),
        ("NaN target", "nan 71.4 71.6 76 68", DEFAULTS),
        ("NaN on", "72 nan 71.6 76 68", DEFAULTS),
        ("NaN off", "72 71.4 nan 76 68", DEFAULTS),
        ("all NaN", "nan nan nan nan nan", DEFAULTS),
        ("preserve target", "70 71.4 71.6 75 67", (70, 69.4, 69.6, 75, 67)),
        ("Ion inverted", "72 71.4 71.6 68 76", DEFAULTS),
        ("Ion equal", "72 71.4 71.6 76 76", DEFAULTS),
        ("Ion noninteger", "72 71.4 71.6 76.5 68", DEFAULTS),
        ("Ion NaN", "72 71.4 71.6 nan 68", DEFAULTS),
    ):
        prefs = root / label
        boot(program, prefs, seed=seed)
        before, after, repaired = boot(program, prefs)
        seeded = tuple("nan" if item == "nan" else f"{float(item):.3f}" for item in seed.split())
        if before != seeded or after != expected or not repaired:
            raise AssertionError(f"{label}: expected repair from {seeded}, got {before}, {after}, {repaired}")
        before_expected = tuple(f"{value:.3f}" for value in expected)
        if boot(program, prefs) != (before_expected, expected, False):
            raise AssertionError(f"{label}: repaired settings did not survive a second boot")
        print(f"PASS {label}: corrected on boot and persisted")


def check_controls(program, root):
    boot(program, root, seed="72 71.4 71.6 76 68")
    if boot(program, root) != (tuple(f"{v:.3f}" for v in DEFAULTS), DEFAULTS, False):
        raise AssertionError("Valid restored settings were overwritten")
    print("PASS valid restored settings preserved")

    for label, command, expected in (
        ("reject on == off", "n 71.6", DEFAULTS),
        ("reject on above off", "n 71.8", DEFAULTS),
        ("reject off == on", "f 71.4", DEFAULTS),
        ("reject off below on", "f 71.2", DEFAULTS),
        ("reject off above target", "f 72.5", DEFAULTS),
        ("reject target below off", "t 71", DEFAULTS),
        ("accept on", "n 71.2", (72, 71.2, 71.6, 76, 68)),
        ("accept off", "f 71.8", (72, 71.4, 71.8, 76, 68)),
        ("accept target", "t 73", (73, 71.4, 71.6, 76, 68)),
        ("reject Ion on == off", "i 68", DEFAULTS),
        ("reject Ion off == on", "j 76", DEFAULTS),
        ("reject fractional Ion heat", "i 76.5", DEFAULTS),
        ("accept Ion on", "i 75", (72, 71.4, 71.6, 75, 68)),
        ("accept Ion off", "j 66", (72, 71.4, 71.6, 76, 66)),
    ):
        prefs = root / label
        _, after, _ = boot(program, prefs, command=command)
        before, after_restart, repaired = boot(program, prefs)
        persisted = tuple(map(float, before))
        if after != expected or persisted != expected or after_restart != expected or repaired:
            raise AssertionError(f"{label}: expected {expected}, got {after}, {persisted}, {after_restart}")
        print(f"PASS {label}: display and saved preferences agree")


def check_extra_controls(program, root):
    for label, command, expected in (
        ("idle default", None, (73, 81)),
        ("idle rejects small gap", "c 70", (73, 81)),
        ("idle accepts", "c 82", (82, 81)),
        ("call cool accepts", "g 83", (73, 83)),
        ("call cool rejects fractional", "g 81.5", (73, 81)),
    ):
        prefs = root / label
        boot(program, prefs, command=command, extra=expected)
        boot(program, prefs, extra=expected)
        print(f"PASS {label}: display and saved preferences agree")


def main():
    with tempfile.TemporaryDirectory(prefix="infinitesp-threshold-") as directory:
        root = Path(directory)
        config = root / f"{NAME}.yaml"
        config.write_text(config_text(), encoding="utf-8")
        shutil.copyfile(ROOT / "firmware/components/infinitesp/infinitesp_core.h", root / "infinitesp_core.h")
        subprocess.run([ESPHOME, "compile", str(config)], check=True)
        program = root / ".esphome" / "build" / NAME / ".pioenvs" / NAME / "program"
        check_extra_controls(program, root / "extra")
        check_recovery(program, root / "recovery")
        check_controls(program, root / "controls")


if __name__ == "__main__":
    main()
