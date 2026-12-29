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
wall edits across subsequent idle ticks. Build 60 returns to build 47
relative thresholds and target-derived calls, with build 52 parking and
build 59 write recovery.
The device flash is Anton's job (OTA); this file is the HA side.
PRs #50–#54 and #56–#59 add no entities and no dashboard changes — the checks
below are unchanged except the version number in §4.1.

## 1. Flash the node

For the first installation on the ESP32-S3 N16R8 use the
[USB replacement procedure](../firmware/README.md#replacing-the-node-with-an-n16r8).
Check that HA points at the new board and that the old board is off the
bus. A new board has no restored preferences. Record Node Uptime,
Node Usable Heap Free, Node Usable Heap Largest Block and Node Last
Failed Allocation with the NAS logger stopped. Repeat after enabling
the logger, comparing at least 15 minutes per interval. Check the
reset reason and confirm the wall mode and room tracking in HA.

For subsequent updates use OTA only with the matching board profile.

1. ESPHome dashboard → device `diy-thermostat` → OTA update.
   Binary: the OTA build (`firmware.ota.bin`, ~1.33 MB).
2. Wait for the node to come back online in HA (ESPHome integration,
   native API port 6053). A reboot restores the last saved switch
   states from flash (`RESTORE_DEFAULT_OFF` defaults to OFF only
   when nothing was ever saved) — a steering switch left ON comes
   back ON, so check it is on rather than assuming it is off.

## 2. What HA discovers on its own

Build 61 replaced relative offsets with absolute room thresholds and
separate Ion heat-on/off settings. Replace obsolete offset cards and
refresh the ESPHome device. Verify these seven settings after discovery. Build 62 confirms the wall reset after steering is disabled, parks after loss of an owned BLE reading, and cancels obsolete steering writes.

- `number.korridor_diy_thermostat_nursery_target_degf` (72),
  `number.korridor_diy_thermostat_nursery_room_heat_on_degf` (71.4),
  `number.korridor_diy_thermostat_nursery_room_heat_off_degf` (71.6).
- `number.korridor_diy_thermostat_ion_heat_on_degf` (76),
  `number.korridor_diy_thermostat_ion_heat_off_degf` (68).
- `number.korridor_diy_thermostat_ion_cool_off_degf` (73),
  `number.korridor_diy_thermostat_ion_cool_on_degf` (81).
- `sensor.korridor_diy_thermostat_node_firmware_version`
  (PR #31)
- `binary_sensor.korridor_diy_thermostat_burner_active`,
  `sensor.korridor_diy_thermostat_idu_heat_stage`,
  `sensor.korridor_diy_thermostat_blower_rpm`,
  `sensor.korridor_diy_thermostat_airflow_cfm` (PR #35)
- `text_sensor.korridor_diy_thermostat_steering_status` (R1) —
  why the nursery law did / did not move the manual pair on the
  last 5 s tick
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

1. **Version:** `sensor.korridor_diy_thermostat_node_firmware_version`
   reads `node-fw build 69`. If it reads an older build, the flash
   did not land — do not trust the new entities yet.
   Remove the obsolete Dump Log card from any saved HA dashboard.
   Verify that the NAS receives firmware.jsonl and bus.jsonl.
   Check the ESPHome API log stream and the four Node Heap / Loop Time
   diagnostics. After a panic, capture the `esp32.crash` report before
   the next reboot and decode its addresses against the ELF of that exact build.
   Check the JSONL stream for complete records across buffer wraparound.
   The queue holds up to 48 lines and 8192 payload bytes without allocating
   per frame. Compare free heap and uptime across several prior crash intervals.
2. **Independent heat settings:** set Target 72, Room Heat On 71.4,
   Room Heat Off 71.6, Ion Heat On 76 and Ion Heat Off 68. The room
   heat call starts at 71.4 and stops at 71.6; wall pair 76/81 then 68/73.
3. **Burner:** check Node Uptime and Node Reset Reason. With steering
   enabled, verify that Off leaves the manual pair unchanged and Heat
   never requests cooling. During a heat call, "Горелка" flips on. Expect a
   delay: the stage shows 1/2 during the ~61–83 s ignition window
   while the burner is still off; the burner flips when the furnace
   CFM jumps to heat airflow. Burner off 2–4 s after the demand
   drops, while the blower keeps its ~2 min rundown. Check Heat Stop Status
   after a room stop. A missing park confirmation or burner-off reading
   after 60 s should raise Heat Stop Warning and a persistent HA notification.
4. **Stage / RPM / CFM live:** during heating, stage reads 1 or 2,
   blower RPM > 0, airflow CFM > 0. Stage is the stage the furnace
   accepted, not flame proof (see `docs/HOW-IT-WORKS.md` §5).
5. **No-heat check (12.12 incident):** with steering on, nursery
   at or below Room Heat On (71.4 °F) and a fresh Room 1 reading (last-updated in HA
   under 15 min), the law must write a heating pair and the wall
   HEAT TO must rise. If it does not, pull the node log (`steering` /
   `InfinitESP` lines) — see `docs/OPEN-ITEMS.md`. The "Steering
   Status" text sensor now answers the first question without a
   console: it shows the reason on the last tick (`ok` / `off` /
   `BLE stale N s` / `BLE out of range` / `clock unsynced` / `NaN` /
   `row cache stale` / `write refused`). If the reason is not
   enough, check the NAS daily firmware.jsonl for the steering and
   InfinitESP messages at the time of the event. Build 69 removes the
   local log ring. A disconnected collector leaves a gap in the log.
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

10. **Thresholds:** target 72, room on/off 71.4/71.6, Ion on/off
    76/68, idle cool 73, call cool 81 gives idle 68/73, heat 76/81, and returns to idle at 71.6.
    Change Ion Heat On while calling and verify the new heat byte plus a
    valid cool gap. A refused/dropped command retries; observe actual
    Wall Manual Heat/Cool Setpoint and burner status before judging success.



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
