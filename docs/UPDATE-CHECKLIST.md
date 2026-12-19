# Update checklist — node flash + HA after the 2026-12-12/13 merges, the 2026-12-15 combined node release and the 2026-12-16 verify-record fixes

What to do, in order, after PRs #29 (nursery offsets), #31 (node
firmware version), #33 (tests), #34 (panel BLE picker), #35 (furnace
telemetry), #37 (docs), the combined node release (F1–F5, B7
node, R1–R4, R6–R8), PR #50 (verify-record fixes), PRs #51–#52
(readback evidence), PRs #53–#54 (queue/age/telemetry guards,
monotonic heartbeat), PR #56 (idle pair target±4), PR #57 (reviewed
core fixes, build 53), PR #58 (integration tests) and PR #59
(review-regression fixes, build 54), PR #61 (manual-pair law, build 55), PR #63
(absolute thresholds, build 56) and PR #64 (manual pair is the call pair,
build 57) have merged. Build 58 (PR #65): the parked pair moves
from (target−4, target+4) to (H−4, C+4) = (71, 83), a refused stop write is
retried (stop-stick fix), and the -Wformat warning in the 400A row-cache-age
log is fixed. No entities change — the checks below are unchanged except the
version number in §4.1 and the idle pair in §4 check 10. Build 59 retries
a dropped/unverified steering write after verification disarms and preserves
wall edits across subsequent idle ticks.
The device flash is Anton's job (OTA); this file is the HA side.
PRs #50–#54 and #56–#59 add no entities and no dashboard changes — the checks
below are unchanged except the version number in §4.1.

## 1. Flash the node (OTA)

1. ESPHome dashboard → device `diy-thermostat` → OTA update.
   Binary: the OTA build (`firmware.ota.bin`, ~1.33 MB).
2. Wait for the node to come back online in HA (ESPHome integration,
   native API port 6053). A reboot restores the last saved switch
   states from flash (`RESTORE_DEFAULT_OFF` defaults to OFF only
   when nothing was ever saved) — a steering switch left ON comes
   back ON, so check it is on rather than assuming it is off.

## 2. What HA discovers on its own

Build 56 removes the Nursery Stop Drop and offset numbers and
brings back Nursery Target plus two absolute threshold numbers.
Delete the obsolete Stop Drop / offset cards (their entities go
unavailable) and refresh the ESPHome device. When the reflashed
node reconnects, the ESPHome integration discovers the new
entities automatically:

Build 57 brings the Manual Heat/Cool cards back to the dashboard
(the numbers stayed in firmware; only the cards were removed in
build 56). After flashing, the restored H/C are the OLD 68/76 —
set Heat to 75 in HA, or the call pair stays 68/76 and the heat
never starts. The numbers are now guarded (cool >= heat + 3) and
step 0.5, defaults 75 / 79 on a clean node.

- `number.korridor_diy_thermostat_nursery_target_degf` (slider 60–80, default 72),
  `number.korridor_diy_thermostat_nursery_heat_on_degf` (71.4) and
  `number.korridor_diy_thermostat_nursery_heat_off_degf` (71.8), and the two Wall Manual Setpoint sensors.
- `text_sensor.korridor_diy_thermostat_node_firmware_version`
  (PR #31)
- `binary_sensor.korridor_diy_thermostat_burner_active`,
  `sensor.korridor_diy_thermostat_idu_heat_stage`,
  `sensor.korridor_diy_thermostat_blower_rpm`,
  `sensor.korridor_diy_thermostat_airflow_cfm` (PR #35)
- `text_sensor.korridor_diy_thermostat_steering_status` (R1) —
  why the nursery law did / did not move the manual pair on the
  last 30 s tick
- `button.korridor_diy_thermostat_dump_log` (R7) — replays the
  last ~100 `steering` / `InfinitESP` log lines to the ESPHome
  log

Check they exist: Settings → Devices & Services → ESPHome →
DIY Thermostat → entities. The IDs above are the expected live IDs
(`korridor_` prefix, current slugify suffix) — they were not yet
confirmed in the live HA before this flash, so if one appears under
a different ID, use the live one and note the mismatch in
`docs/HOME-ASSISTANT.md` instead of renaming the live entity.

## 3. Apply the updated dashboard

Editing `home-assistant/ha-dashboard-mushroom.yaml` in the repo does
**not** change the live HA. Either:

- **Re-import (whole file):** open the "Термостат" dashboard → ⋮ →
  Edit dashboard → ⋮ → Raw configuration editor, delete the
  contents, paste the whole repo file, save; or
- **Add the new cards manually** in the UI editor: two offset number
  cards in "Управление", the four-card "Печь" section, and the
  firmware-version chip in "Комнаты".

New cards in this update: "Включение (сдвиг)" and "Выключение
(сдвиг)" (offsets), "Горелка" (Burner Active), "Ступень нагрева"
(IDU heat stage), "Вентилятор" (blower RPM), "Расход воздуха"
(airflow CFM), and the node-fw version chip.

## 4. Verify after flashing

1. **Version:** `text_sensor.korridor_diy_thermostat_node_firmware_version`
   reads `node-fw build 60`. If it reads an older build, the flash
   did not land — do not trust the new entities yet.
2. **Thresholds move the law:** set Target 72, Heat On 71.4,
   Heat Off 71.8, steering on. Heat must start at 71.4 °F and stop
   at 71.8 °F (Room 1 sensor). The steering log line shows
   `target=72.0 on=71.4 off=71.8`.
3. **Burner:** during a heat call, "Горелка" flips on. Expect a
   delay: the stage shows 1/2 during the ~61–83 s ignition window
   while the burner is still off; the burner flips when the furnace
   CFM jumps to heat airflow. Burner off 2–4 s after the demand
   drops, while the blower keeps its ~2 min rundown.
4. **Stage / RPM / CFM live:** during heating, stage reads 1 or 2,
   blower RPM > 0, airflow CFM > 0. Stage is the stage the furnace
   accepted, not flame proof (see `docs/HOW-IT-WORKS.md` §5).
5. **No-heat check (12.12 incident):** with steering on, nursery
   at or below Heat On (71.4 °F) and a fresh Room 1 reading (last-updated in HA
   under 15 min), the law must write a heating pair and the wall
   HEAT TO must rise. If it does not, pull the node log (`steering` /
   `InfinitESP` lines) — see `docs/OPEN-ITEMS.md`. The "Steering
   Status" text sensor now answers the first question without a
   console: it shows the reason on the last tick (`ok` / `off` /
   `BLE stale N s` / `BLE out of range` / `clock unsynced` / `NaN` /
   `row cache stale` / `write refused`). If the reason is not
   enough, press "Dump Log" and read the replayed ring in the
   ESPHome log.
6. **Steering status values:** with steering on and a fresh Room 1
   reading, the status reads `ok` while the law is driving, and
   `off` with steering off. Turn steering off and on — the boot
   line in the log must state the restored state
   (`steering = ON/OFF (restore)`).
7. **B7 discard:** a Room 1 reading outside −10…50 °C is discarded —
   the status reads `BLE out of range` and the law writes nothing
   (no pair change). Normal readings in range steer as before.
8. **Readback behavior (R2):** a setpoint change goes out once; the
   wall serves it on the next poll. A refused write logs
   `VERIFY MISMATCH` once and repeats once (at most once per
   45 s) — no blind retransmits in the log.
9. **Verify fixes (PR #50):** under normal operation nothing
   changes visibly — writes verify as before, repeats still follow
   only a mismatch. The fixes show only in the failure paths: a
   write dropped before TX logs `verification disarmed` instead of
   being "verified" by the next poll, and a repeat never creates a
   pair the normal path would refuse. No live check forces these
   paths; they are covered by the host scenario (scenario 5).

10. **Thresholds:** at target 72 / on 71.4 / off 71.8, the
    idle wall pair is (H−4, C+4) = 71/83 with the defaults; at 71.4 °F it becomes the manual
    pair (75/79 with the defaults — the pair the owner set in
    HA, not a pair computed from the target); at 71.8 °F it
    returns to 71/83. A manual edit at the wall is adopted into
    H/C instead of being overwritten (build 57). With an
    invalid triple (e.g. target 71.0 below heat off 71.8) the
    status reads `invalid thresholds` and the law issues no
    write; with an invalid manual pair it reads `invalid manual
    pair`. The Nursery Stop Drop and offset entities are gone.

## 5. What is still pending — NOT in this update

- **Panel build 28** bench verdict and the panel BLE picker (PR #34)
  bench check: panel items, separate from this node update.
- **HA package** (`firmware/home-assistant.yaml`): still not
  installed; its `diy_thermostat_*` IDs need adapting to the live
  `korridor_` prefix before install.
- **B7 panel fallback** (onboard SHT40 + on-screen "sensor
  unavailable"): on hold — the owner said 2026-12-15 "Пока панель
  не трогай", he has local changes in his panel working copy.
- **`sam_ascii` UART guard:** the same risk class as the R6
  `bus_jsonl` guard (a tap on the bus UART), not guarded yet —
  a follow-up, not in this release.
