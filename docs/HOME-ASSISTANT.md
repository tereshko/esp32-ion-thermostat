# Home Assistant

The HA half of the thermostat: how the node shows up in Home Assistant,
what every entity does, the Mushroom dashboard, and the ID mismatches
between this repo and the live installation. Read this before editing
any dashboard or HA file.

Source of truth for entities: `firmware/thermostat.yaml` (node) and
`firmware/components/infinitesp/auto_entities.py` (hub-spawned telemetry).
The HA package is `firmware/home-assistant.yaml`. The dashboard is
`home-assistant/ha-dashboard-mushroom.yaml`.

## The node in Home Assistant

- The node is an ESPHome device: `name: diy-thermostat`, friendly name
  "DIY Thermostat" (`firmware/thermostat.yaml` substitutions). It joins
  HA through the ESPHome integration (native API, default port 6053);
  Wi-Fi credentials come from `secrets.yaml`, never from the repo.
  OTA updates use the ESPHome `ota:` block.
- There is deliberately **no `climate` entity** in this build, and no
  entity shows a "wall current temperature": this Ion does not serve
  one to a SAM (see `docs/HOW-IT-WORKS.md` §6). Control is the ten
  setpoint numbers + the mode select + the switches below.
- The node also serves a read-only ASCII console on TCP 23 and a bus
  capture stream (JSONL) on TCP 2373 — LAN trust only, no
  authentication (see `docs/ENTITY-INDEX.md`).

## Entity inventory (as defined in `firmware/thermostat.yaml`)

Entity IDs below are the **repo-predicted** ones: device name
`diy-thermostat` + the ESPHome 2026.10.0 slug of the entity name
(verified: `slugify("Nursery Target °F")` → `nursery_target_f`).
The live installation uses different IDs — see
[Live-vs-repo ID mismatch](#live-vs-repo-id-mismatch).

### Sensors (read-only)

| Entity (repo-predicted) | What it is |
|---|---|
| `sensor.diy_thermostat_room_1_temperature` | Nursery BLE sensor (LYWSD03MMC, ATC), °C. The steering input. |
| `sensor.diy_thermostat_room_1_humidity` | Nursery humidity, %. |
| `sensor.diy_thermostat_room_1_battery` | Nursery sensor battery, %. |
| `sensor.diy_thermostat_room_2_temperature` | Second room, telemetry only (not a steering input). |
| `sensor.diy_thermostat_room_2_humidity` | Second room humidity, %. |
| `sensor.diy_thermostat_room_2_battery` | Second room battery, %. |
| `sensor.diy_thermostat_wifi_signal` | Node Wi-Fi signal (diagnostic). |
| `sensor.diy_thermostat_home_fan_mode` / `away` / `sleep` / `wake` / `manual_fan_mode` | Mirror of the 400A fan byte per activity: 0 Auto, 1 Low, 2 Med, 3 High; −1 = row not cached yet. Read-only, update every 60 s. |
| `sensor.diy_thermostat_bus_reply_age` | Age of the last bus reply, seconds (diagnostic); −1 = none yet. |
| `text_sensor.diy_thermostat_node_firmware_version` | Node firmware version, e.g. `node-fw build 31` (PR #31; constant `kNodeFwVersion`, bumped per node PR). Diagnostic — proves which build the live node runs. Live ID (confirmed 2026-12-16, HA 2026.8.3): `sensor.korridor_diy_thermostat_node_firmware_version`, state `node-fw build 47`. HA exposes ESPHome text sensors as `sensor` entities, not `text_sensor`. |
| `text_sensor.diy_thermostat_steering_status` | Steering status (R1): why the nursery law did / did not move the manual pair on the last 5 s tick — `ok` / `off` / `BLE stale N s` / `BLE out of range` / `clock unsynced` / `NaN` / `row cache stale` / `write refused`. Diagnostic, published from the 5 s tick. Live ID (confirmed 2026-12-16): `sensor.korridor_diy_thermostat_steering_status`, state `off` (nursery switch off). |

### Binary sensors

| Entity (repo-predicted) | What it is |
|---|---|
| `binary_sensor.diy_thermostat_device_status` | ESPHome status platform: node online. |
| `binary_sensor.diy_thermostat_bus_healthy` | Bus-health gate input, checked every second and published on change. |
| `binary_sensor.diy_thermostat_burner_active` | Burner Active (PR #35, `device_class: heat`), checked every second and published on change. Furnace reply `0306` bytes [5..6]: `02 A8` burning vs `00 C8` otherwise; forced 0 while the thermostat's `0305` marker byte [11] is `0x00` (commissioning transient). 120 s freshness gate — stale/missing reads unknown, never a frozen ON. Live ID: `binary_sensor.korridor_diy_thermostat_burner_active` (confirmed 2026-12-16, state `off`). Stage (0306/0316), blower RPM and airflow CFM are hub-spawned sensors, see below. |

### Numbers — the ten setpoint numbers

Heat/cool for each 400A activity (home / away / sleep / wake /
manual), `number.diy_thermostat_<activity>_<heat|cool>_setpoint`.
Heat 50–85 °F, cool 60–99 °F, step 1, mode box. Setting one runs its
`set_action` **once**: a guarded write through the hub write-core
(SAM on, range, fresh cache ≤ 90 s, deadband on the resulting pair,
equality no-op, bus-health gate, global 10 s rate limit). After the
attempt the number re-publishes the **stored** byte, so a refused
write visibly snaps back instead of showing a phantom value.

A 45 s read-back sync publishes the stored 400A bytes into these ten
numbers. Consequence: after the wall re-seeds an entry, or a profile
is edited at the wall, the numbers converge to the wall's values
within one poll cycle + one sync tick. The numbers show the node's
stored bytes, not a live bus re-read on demand.

### Heat stop and reboot diagnostics

The room controller checks the thresholds every 5 s. The 1 s publisher reports the last valid wall mode, burner changes and the stop result. The wall's own polling cadence still affects mode and setpoint confirmation. Node Uptime and Node Reset Reason help distinguish a reboot from an API reconnect.

Heat Stop Status reports the parked pair and fresh burner feedback separately. Heat Stop Warning turns on after 60 s if the park or burner-off response is missing. Install the updated HA package for a persistent notification. Ion still controls the gas valve.

### Numbers — steering and feature settings (local only, never touch the bus)

| Entity (repo-predicted) | Range / default | What it is |
|---|---|---|
| `number.diy_thermostat_nursery_target_f` | 60–80 °F, default 72, step 0.5 | Nursery target; the heat/idle/cool wall pairs are built from it. |
| `number.diy_thermostat_nursery_room_heat_on_f` | 50–90 °F, default 71.4, step 0.1 | Room temperature at or below which heat starts. |
| `number.diy_thermostat_nursery_room_heat_off_f` | 50–90 °F, default 71.6, step 0.1 | Room temperature at or above which heat stops; must exceed the on threshold and be at or below target. |
| `number.diy_thermostat_ion_heat_on_f` | 51–96 °F, default 76, step 1 | Ion heat setpoint during the room heat call. |
| `number.diy_thermostat_ion_heat_off_f` | 50–95 °F, default 68, step 1 | Ion parked heat setpoint; must be below Ion Heat On. |
| `number.diy_thermostat_ion_cool_off_f` | Default 73 °F | Idle cooling setpoint. |
| `number.diy_thermostat_ion_cool_on_f` | Default 81 °F | Heat-call cooling setpoint. |
| `number.diy_thermostat_fan_minutes_per_hour` | 5–60, default 15 | Circulation budget, minutes per hour (call minutes credited). Hidden while automations are off. |
| `number.diy_thermostat_ha_heartbeat` | 0–2,000,000,000, step 1 | HA writes the current epoch every 5 min. The node measures elapsed time from local receipt using its monotonic clock. Zero clears the heartbeat, and every reboot starts unarmed. Never hidden: the HA heartbeat automation must be able to write it even while automations are off. |
| `number.diy_thermostat_deadman_hours` | 1–24 h, default 6 | Dead-man limit. Hidden while automations are off. |

### Select and switches

| Entity (repo-predicted) | What it is |
|---|---|
| `select.diy_thermostat_hvac_mode` | Wall system mode: Off / Heat / Cool / Auto / Fan Only. One guarded 4605 write (byte 8) per choice; the 1 s publisher mirrors the mode the thermostat actually serves, so a wall-side flip lands here within ~45 s. Fan Only was not separately live-tested. |
| `switch.diy_thermostat_nursery_temperature_control` | Nursery Temperature Control (D12). `RESTORE_DEFAULT_OFF` restores the last saved state from flash — a switch left ON comes back ON — and defaults to OFF only when nothing was ever saved (ESPHome 2026.10.0); it does NOT mean "stays off after every reboot" (correction 2026-12-15, proven from ESPHome source). Turning it **off** writes the mode-aware switch-off reset pair once (Heat: heat = target; Cool: cool = target; otherwise target / target+3). One-shot, no retry. |
| `switch.diy_thermostat_fan_circulation` | Fan circulation gate. Hidden while automations are off. |
| `switch.diy_thermostat_fan_control_enable` | First-test gate for the 400A fan byte. Hidden while automations are off. |
| `switch.diy_thermostat_deadman_return` | Arms the dead-man return. Hidden while automations are off. |

### Buttons

| Entity (repo-predicted) | What it is |
|---|---|
| `button.diy_thermostat_dump_log` | "Dump Log" (R7). Replays the last ~100 `steering` / `InfinitESP` log lines (RAM ring, ~11.7 KiB worst case, no SD/Flash) to the ESPHome log, oldest first, so a silent steering exit — like the 2026-12-12 03:47 no-heat — can be read after the fact. Diagnostic; writes nothing to the bus and changes no state. |

### Hub-spawned telemetry (not in the YAML)

The `infinitesp` component spawns these itself
(`firmware/components/infinitesp/auto_entities.py`, `SYSTEM_CORE`
plus diagnostics): `binary_sensor.diy_thermostat_compressor_running`,
`sensors`: outdoor temperature, blower RPM, airflow CFM, IDU static
pressure, IDU heat stage, vacation min/max temp, filter/UV/humidifier/
ventilator levels, ODU outdoor/coil temp, ODU stage, commanded stage,
operating mode, line voltage; `text_sensor.diy_thermostat_heat_source`,
fault history; diagnostic counters (IDU/ODU cycles/hours, defrost,
power-on) and thermostat identity text sensors (Wi-Fi SSID/MAC,
dealer, manufacture dates, InfinitESP version). They are
passively-snooped bus values — read-only.

### Not present

- No climate entity, no wall-temperature entity (by design, §6).

## The HA package (`firmware/home-assistant.yaml`) — NOT installed

Status: the package is **not installed** (decisions D10/D11,
`docs/STATUS-AND-PLAN.md`). Profiles, the heartbeat and the dead-man
are configured off; setpoints are driven manually and by the nursery
steering law. Install path is in the file header (packages folder +
`!include_dir_named packages` in `configuration.yaml`, then restart).

What it adds when installed: Day/Evening/Night profiles (10:00 /
17:30 / 00:00) written into the manual 400A row; hold modes
(Schedule / Temporary Hold / Permanent Hold / Vacation, vacation pair
55/85 °F); the 5-minute heartbeat into `number.*_ha_heartbeat`; a
node-offline alert (> 1 h unavailable); a filter reminder from real
blower hours (`binary_sensor.furnace_running` = compressor running OR
blower RPM > 0; `sensor.filter_runtime_hours`).

Caveat: the package references the **repo-predicted**
`diy_thermostat_*` entity IDs (see the `ENTITY IDS` note in its
header). On the live installation those IDs do not all exist — see
the mismatch section below. Installing it as-is on the live HA would
reference non-existent entities; adapt the prefix first.

## Optional burner-start counter

Install `home-assistant/ha-burner-starts.yaml` as a separate HA package.
The automation increments a restored counter only when the physical Burner
Active binary sensor changes from `off` to `on`; attribute updates, reconnects
from `unknown`/`unavailable`, and a burner already on at midnight do not count.
The daily utility meter resets at local midnight and the lifetime total
persists across HA restarts. Counting starts when the package is installed;
ignitions while Home Assistant is disconnected cannot be reconstructed.
The Mushroom dashboard shows both counts under the furnace section.

## The Mushroom dashboard (`home-assistant/ha-dashboard-mushroom.yaml`)

A single-view dashboard ("Термостат", view "Дом", sections layout,
max 2 columns) built on
[Mushroom cards](https://github.com/piitaya/home-assistant-mushroom)
(`custom:mushroom-*`).

### Installing Mushroom

1. Install HACS if it is not present, then in HACS → Frontend search
   "Mushroom", install, and restart Home Assistant.
2. After the restart the `custom:mushroom-*` card types are available
   in the dashboard editor. No YAML configuration of Mushroom itself
   is needed.

### Importing the dashboard

1. Settings → Dashboards → Add dashboard → give it a title
   ("Термостат").
2. Open the new dashboard → ⋮ → Edit dashboard → ⋮ → Raw
   configuration editor, delete the placeholder, paste the whole
   contents of `home-assistant/ha-dashboard-mushroom.yaml`, save.
3. The file is the dashboard as it runs on the live installation —
   including the live entity IDs (see the mismatch section). On a
   fresh install from this repo, adapt the `korridor_` prefix first.

### What each card shows

- **Nursery template card** (top): Room 1 temperature
  (`sensor.diy_thermostat_room_1_temperature`) and the nursery
  manual H/C pair as secondary text. Icon turns orange while Nursery
  Temperature Control is on, grey otherwise.
- **Outdoor template card**: `sensor.diy_thermostat_outdoor_temperature`
  (hub-spawned ODU value), secondary text "Улица".
- **Слежение и диагностика (Steering & diagnostics) grid** (PR #48,
  build 47): \"Статус слежения за детской\" — Steering Status
  template card, text is the status itself (`ok` / `off` /
  `BLE stale N s` / `BLE out of range` / `clock unsynced` / `NaN` /
  `row cache stale` / `write refused` / `invalid thresholds` /
  `invalid Ion heat settings`); icon green when `ok`, grey when `off`, red otherwise.
  \"Dump Log\" — template card whose tap presses
  `button.*_dump_log` (R7, replays the last ~100 log lines).
  \"Прошивка узла\" — node firmware version entity card (PR #31,
  moved here from the Rooms chips, e.g. `node-fw build 47`).
- **Управление (Control) grid**:
  - Mode select — `select.*_hvac_mode`.
  - \"Цель\" — Nursery Target, slider display.
  - Room Heat On/Off — absolute BLE thresholds; Ion Heat On/Off — wall heat setpoints.
  - \"Держать по детской\" — the nursery control switch.
  - \"Тепло вручную\" / \"Холод вручную\" — manual heat/cool setpoint
    numbers (manual operation with steering off), box display.
- **Печь (Furnace) grid** (PR #35): \"Горелка\" — Burner Active;
  \"Ступень нагрева\" — IDU heat stage (0/1/2, accepted demand, not
  flame proof); \"Вентилятор\" — blower RPM; \"Расход воздуха\" —
  airflow CFM.
- **Комнаты (Rooms) chips**: Room 1 temperature, Room 1 humidity,
  Room 2 temperature, heat source text, bus-healthy chip.

Post-flash sequence for these cards: `docs/UPDATE-CHECKLIST.md`.

### Not in the dashboard yet

Nothing known — the offset cards (PR #29), the furnace section
(PR #35), the firmware-version card (PR #31) and the steering-status
card, Dump Log button and offset move (PR #48, build 47) all landed
in the repo dashboard.

A second workspace file, `ha-simple-thermostat-card.yaml` (not in
this repo), is a plain Tile-card stack using the **repo-predicted**
`diy_thermostat_*` IDs — it does not match the live HA either (see
below). It is kept as a reference for a fresh install.

## Live-vs-repo ID mismatch

The dashboard file as shipped mixes two device prefixes. This is not
a typo — it matches the live installation, and "fixing" it to the
repo names would break the live dashboard.

| Dashboard entity | Repo-predicted entity | Status |
|---|---|---|
| `sensor.diy_thermostat_room_1_temperature` | same | ✓ matches |
| `sensor.diy_thermostat_room_1_humidity` | same | ✓ matches |
| `sensor.diy_thermostat_outdoor_temperature` | same (hub-spawned) | ✓ matches |
| `sensor.diy_thermostat_heat_source` | same (hub-spawned text sensor) | ✓ matches |
| `select.korridor_diy_thermostat_hvac_mode` | `select.diy_thermostat_hvac_mode` | ✗ prefix differs — live ID is `korridor_` |
| `number.korridor_diy_thermostat_nursery_target_degf` | `number.diy_thermostat_nursery_target_f` | Restored build 60 ID; verify after discovery. |
| `number.korridor_diy_thermostat_nursery_room_heat_on_degf` | `number.diy_thermostat_nursery_room_heat_on_f` | New build 61 entity. |
| `number.korridor_diy_thermostat_nursery_room_heat_off_degf` | `number.diy_thermostat_nursery_room_heat_off_f` | New build 61 entity. |
| `number.korridor_diy_thermostat_ion_heat_on_degf` | `number.diy_thermostat_ion_heat_on_f` | New build 61 entity. |
| `number.korridor_diy_thermostat_ion_heat_off_degf` | `number.diy_thermostat_ion_heat_off_f` | New build 61 entity. |
| `switch.korridor_diy_thermostat_nursery_temperature_control` | `switch.diy_thermostat_nursery_temperature_control` | ✗ prefix differs — live ID is `korridor_` |
| `number.korridor_diy_thermostat_manual_heat_setpoint` | `number.diy_thermostat_manual_heat_setpoint` | ✗ prefix differs — live ID is `korridor_` |
| `number.korridor_diy_thermostat_manual_cool_setpoint` | `number.diy_thermostat_manual_cool_setpoint` | ✗ prefix differs — live ID is `korridor_` |
| `sensor.korridor_diy_thermostat_room_2_temperature` | `sensor.diy_thermostat_room_2_temperature` | ✗ prefix differs — live ID is `korridor_` |
| `binary_sensor.korridor_diy_thermostat_bus_healthy` | `binary_sensor.diy_thermostat_bus_healthy` | ✗ prefix differs — live ID is `korridor_` |
| `sensor.korridor_diy_thermostat_node_firmware_version` | `text_sensor.diy_thermostat_node_firmware_version` | ✗ domain, prefix differ — live ID is a `sensor`, not a `text_sensor` (PR #31, confirmed 2026-12-16, state `node-fw build 47`) |
| `binary_sensor.korridor_diy_thermostat_burner_active` | `binary_sensor.diy_thermostat_burner_active` | ✗ prefix differs — live ID is `korridor_` (PR #35, confirmed 2026-12-16, state `off`) |
| `sensor.diy_thermostat_idu_heat_stage` | `sensor.diy_thermostat_idu_heat_stage` | ✓ same — hub-spawned sensors keep the `diy_` prefix live (PR #35, confirmed 2026-12-16) |
| `sensor.diy_thermostat_blower_rpm` | `sensor.diy_thermostat_blower_rpm` | ✓ same — hub-spawned sensors keep the `diy_` prefix live (PR #35, confirmed 2026-12-16) |
| `sensor.diy_thermostat_airflow_cfm` | `sensor.diy_thermostat_airflow_cfm` | ✓ same — hub-spawned sensors keep the `diy_` prefix live (PR #35, confirmed 2026-12-16) |

Why:

- **Prefix.** The live HA registered the control entities under the
  device name `korridor-diy-thermostat`, while the repo YAML declares
  `name: diy-thermostat`. The read-only sensors kept the `diy_`
  prefix in the live registry. Cause of the split was not established
  from the repo — do not guess it here; the table above is the
  observed fact. Any new entity the node exposes appears under the
  live device's name.
- **Suffix `_degf` vs `_f`.** The new Stop Drop entity is expected
  under the live device prefix; verify its ID after flashing build 55.
  The previous offset entities keep their live IDs.
- **Domain `sensor` vs `text_sensor`.** HA 2026.8.3 exposes ESPHome
  text sensors as `sensor` entities, not `text_sensor`: the live
  version and steering-status entities are
  `sensor.korridor_diy_thermostat_node_firmware_version` and
  `sensor.korridor_diy_thermostat_steering_status` (confirmed
  2026-12-16). Dashboard cards must use the `sensor` domain for
  them.

Rules for future edits:

1. Dashboard edits use the **live** IDs: `korridor_` for the YAML
   template entities (control numbers, mode select, switch, burner,
   version, steering status, Dump Log), `_degf` for the °F numbers
   (stop drop, on/off offsets), `diy_` for the hub-spawned sensors
   (stage, blower RPM, airflow CFM, Room 1, outdoor), and the
   `sensor` domain (not `text_sensor`) for the version and
   steering-status entities. When in doubt, read the live IDs from
   HA Developer Tools → States, never from the repo prediction.
2. New files (package, dashboard variants) written from this repo use
   the **repo-predicted** IDs — and must be adapted to the live
   prefix before use on the live HA.
3. Never "fix" the shipped dashboard's IDs to the repo names without
   renaming the live entities first (HA: device → rename entities),
   or the live dashboard breaks.

## HA-side facts that explain past confusion

- **A temperature on a card is not proof of fresh data.** The
  steering law writes nothing when the Room 1 BLE data is older than
  900 s, but the HA card keeps showing the last value. Check the
  entity's last-updated time when heat does not start.
- **Manual H/C are persisted inputs.** Set the heat and cool manual
  numbers to the desired nursery limits and D to the stop drop.
  The wall bytes change between (H,C+D), (H−D,C) and (H−D,C+D).
  Read-back is shown by the two Wall Manual Setpoint sensors. With
  steering off, an external number change also requests a guarded
  wall-side write; check the wall sensor for adoption.
- **D11 (manual-only mode).** `automations: "false"` +
  `automations_internal: "true"`: fan circulation, dead-man return,
  the heartbeat numbers and the profile package are inert/hidden.
  Only manual setpoint writes (a person, in HA or at the wall) and
  the nursery law can move the 400A row. Flip both substitutions
  together to enable the features, and only with a supervised UI.
- **Wall contract.** The Ion must run its Touch-N-Go MANUAL entry
  for the manual-row values to govern. If the wall is on a schedule
  profile, HA setpoint writes land in the row but do not drive the
  equipment.
