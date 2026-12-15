# Update checklist — node flash + HA after the 2026-12-12/13 merges

What to do, in order, after PRs #29 (nursery offsets), #31 (node
firmware version), #33 (tests), #34 (panel BLE picker), #35 (furnace
telemetry) and #37 (docs) have merged. The device flash is Anton's
job (OTA); this file is the HA side.

## 1. Flash the node (OTA)

1. ESPHome dashboard → device `diy-thermostat` → OTA update.
   Binary: the OTA build (`firmware.ota.bin`, ~1.33 MB).
2. Wait for the node to come back online in HA (ESPHome integration,
   native API port 6053). A reboot turns the nursery steering switch
   **off** (`RESTORE_DEFAULT_OFF`) — turn it back on if steering
   should run.

## 2. What HA discovers on its own

Nothing to install or update in HA itself. When the reflashed node
reconnects, the ESPHome integration discovers the new entities
automatically:

- `number.korridor_diy_thermostat_nursery_on_offset_f` and
  `number.korridor_diy_thermostat_nursery_off_offset_f` (PR #29)
- `text_sensor.korridor_diy_thermostat_node_firmware_version`
  (PR #31)
- `binary_sensor.korridor_diy_thermostat_burner_active`,
  `sensor.korridor_diy_thermostat_idu_heat_stage`,
  `sensor.korridor_diy_thermostat_blower_rpm`,
  `sensor.korridor_diy_thermostat_airflow_cfm` (PR #35)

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
   reads `node-fw build 35`. If it reads an older build, the flash
   did not land — do not trust the new entities yet.
2. **Offsets move the law:** set nursery target 72, On Offset 0.8,
   Off Offset 0.2, steering on. Heat must start at 71.2 °F and stop
   at 71.8 °F (Room 1 sensor). The steering log line shows
   `on=0.8 off=0.2`.
3. **Burner:** during a heat call, "Горелка" flips on. Expect a
   delay: the stage shows 1/2 during the ~61–83 s ignition window
   while the burner is still off; the burner flips when the furnace
   CFM jumps to heat airflow. Burner off 2–4 s after the demand
   drops, while the blower keeps its ~2 min rundown.
4. **Stage / RPM / CFM live:** during heating, stage reads 1 or 2,
   blower RPM > 0, airflow CFM > 0. Stage is the stage the furnace
   accepted, not flame proof (see `docs/HOW-IT-WORKS.md` §5).
5. **No-heat check (12.12 incident):** with steering on, nursery
   below target − 0.7 and a fresh Room 1 reading (last-updated in HA
   under 15 min), the law must write a heating pair and the wall
   HEAT TO must rise. If it does not, pull the node log (`steering` /
   `InfinitESP` lines) — see `docs/OPEN-ITEMS.md`.

## 5. What is still pending — NOT in this update

- **Core fixes F1–F5** (exact 35-byte rows, 64-bit clock, TX-time
  verdict, poll-miss exemption, REG? bus-busy gate): under
  verification, not merged. They come with their own PR and their
  own flash — and will bump `kNodeFwVersion` past 35.
- **Steering-status sensor (R1):** no text sensor explains yet why
  steering silently exits (off / BLE stale / cache stale / refused).
  Pending implementation.
- **Unified steering** (manual setpoint is the target, no separate
  nursery target): proposal awaiting Anton's go — not implemented.
- **Panel build 28** bench verdict and the panel BLE picker (PR #34)
  bench check: panel items, separate from this node update.
- **HA package** (`firmware/home-assistant.yaml`): still not
  installed; its `diy_thermostat_*` IDs need adapting to the live
  `korridor_` prefix before install.
