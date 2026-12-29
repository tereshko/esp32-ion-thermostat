# Node firmware

The unified ESPHome build for the ESP node on the Ion bus, plus its
Home Assistant package. Background and protocol details:
[`docs/HOW-IT-WORKS.md`](../docs/HOW-IT-WORKS.md).

## Files

- `thermostat.yaml` — shared node firmware and classic ESP32 profile.
- `thermostat-s3.yaml` — ESP32-S3-DevKitC-1 N16R8 profile (16 MB flash,
  8 MB octal PSRAM). It includes the same control logic and UART mapping.
- `components/` — the local ESPHome components: the hardened
  InfinitESP-derived bus component (telemetry + the single guarded
  400A write-core), the bus JSONL capture streamer, the ASCII console,
  and the RMT UART for auto-direction transceiver boards.
- `home-assistant.yaml` — HA package: Day/Evening/Night profiles,
  hold modes, the 5-minute heartbeat the node's dead-man return
  watches, offline alert, filter-hours reminder.
- `secrets.yaml.example` — copy to `secrets.yaml` and fill in.

## Build and flash

1. Copy `secrets.yaml.example` to `secrets.yaml`; set Wi-Fi and the
   BLE sensor MAC addresses (the ones in the configs are
   placeholders).
2. For the classic ESP32 use `esphome run thermostat.yaml`. For a new
   N16R8 use `esphome run thermostat-s3.yaml --device COMx` with the
   new board's USB serial port. Verify the module marking first. Never
   send an S3 binary to the classic ESP32 by OTA.
3. In Home Assistant, include `home-assistant.yaml` as a package and
   check the two entity ids the package references against your own:
   `binary_sensor.diy_thermostat_compressor_running` and
   `sensor.diy_thermostat_blower_rpm`.

### Replacing the node with an N16R8

Keep the RS-485 adapter disconnected during the first USB flash. Verify
the boot log reports 8 MB PSRAM. Power down before moving the adapter.
The old node must be disconnected before the new node joins the bus.
Both use the same SAM address (0x92). Connect the adapter's TXD to
GPIO16, RXD to GPIO17, VCC to 3V3 and GND to GND. Check the pin labels
on the new board before connecting it.

The new board starts with fresh preferences. Check the HA integration
for the new MAC, confirm the saved settings and enable room tracking
only after the room sensor and wall mode are confirmed.

The S3 profile requires PSRAM. ESP-IDF prefers external memory for
ordinary allocations above 128 bytes, reserves 32 KiB of internal memory
for internal-only requests and prefers PSRAM for the TCP queues. The API
allows three clients and a send queue of four messages per connection.
This limit does not cap the API’s separate deferred batch.

Build 69 uses INFO logging and limits JSONL capture to two TCP clients.
The NAS collector reads firmware logs on API port 6053 and bus frames
on port 2373. With the local Dump Log ring removed, a collector outage
leaves a gap in the firmware log.

## Operating contract (do not relax)

- Setpoint writes only while the wall control is in Touch-N-Go
  Manual; the thermostat re-seeds the manual slot from the active
  profile at every mode/profile change.
- All writes go through the single write-core: full-table
  read-modify-write, cool ≥ heat + 3 °F (when the write changes
  the pair), cached image ≤ 90 s old (dedicated 45 s row poll),
  bus healthy (a thermostat reply within 60 s), 10 s global rate
  limit, and post-write verification against the next real reply
  (no write ACK exists in this dialect; mismatches are logged).
- There is deliberately **no climate entity**. The stock climate
  component's extra write paths into the (dead) SAM mirror caused a
  furnace communication fault in this installation; plain number
  entities plus the write-core are the whole control surface.
- Sensor steering never writes on stale sensor data (>15 min).
- The dead-man return is off by default; arm it only after the
  heartbeat automation runs reliably.

## Standing safety warning (read before touching the config)

The write-core's eight guards live in **one** hub function
(`write_comfort_bytes_()`). The vendored hub also contains 13 stock
upstream setters that write the SAM tables with **no** guards, and
the console component contains ~250 lines of compiled-but-disabled
stock write verbs. In the shipped config all of them are
unreachable — but that unreachability is a property of **this
YAML**, not of the code. Therefore, permanently:

- never add a `climate:` block (the stock one is what caused the
  2026-11-24 incident — see `docs/firmware-history/PHASE5.md` §1);
- never remove the early `return` that disables `!` lines in the
  `sam_ascii` component;
- never call hub setters (`set_zone_*`, `set_system_mode`,
  `apply_activity`, `command_setpoint_half`, …) from YAML lambdas —
  every write goes through `write_activity_*` / the write-core.

The ten setpoint numbers carry **no** `object_id:` pins —
`thermostat.yaml` contains none. Their Home Assistant entity ids are
whatever ESPHome derives from the device and entity names, and the
HA package (`home-assistant.yaml`) relies on those ids being exactly
what they are today: they are hardcoded there (see
`TODO-REVIEW-2026-12-05.md` in the repository root). Renaming the
device or the numbers in the YAML will silently break the package.

Build 55: Manual Heat/Cool setpoints are persistent nursery limits H/C.
Nursery Stop Drop D replaces the separate Nursery Target. Run
`python tools/package_node.py node-fw.zip` from the repository root to
prepare the source kit without credentials or build caches.
