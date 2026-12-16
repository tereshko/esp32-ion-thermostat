# Open items — the consolidated index

Every open item in one place, grouped by what blocks it. The detail
for most items lives in the three TODO files at the repository root;
this index exists so nothing depends on remembering which file holds
what.

- `../TODO-REVIEW-2026-12-05.md` — node firmware + HA package review
  (items 1–19).
- `../TODO-PANEL-2026-12-06.md` — panel queue (F-10, PERF_LOG, UI
  queue).
- `../TODO-REVIEW-2026-12-07.md` — the 2026-12-07 review outcome
  (A1–B7 and the LOW list).

## Waiting for an owner's decision

- **A1 / R2 — security hardening of the node and panel APIs**
  (encryption keys, OTA password, fallback AP password). The owner
  deferred this explicitly on 2026-12-08: *"Don't touch the keys for
  now. Put it in the todo."* **Do not implement, and do not reflash
  the live node for it, until the owner reopens it.**
  `../TODO-REVIEW-2026-12-05.md` item 12, `../TODO-REVIEW-2026-12-07.md`.
- **B3 — PIN behaviour at boot.** Today the panel always boots to the
  main screen and the PIN attempt counters are RAM-only (power loss
  resets them — protection against accidental presses, not against
  physical access). Whether boot should ask for the PIN is
  undecided. `../TODO-REVIEW-2026-12-07.md`.
- **B7 — nursery sensor range check — CLOSED 2026-12-15
  (owner's decision).** The steering law checked NaN and
  staleness (900 s) but not plausibility; a sensor reporting
  garbage in range would steer. Decision: accept −10…50 °C
  (inclusive); a reading outside is discarded and the law
  stays silent exactly as if there were no temperature at
  all — no pair writes. Implemented in the pure core
  (`infinitesp_core::steer_sensor_reason`, reason enum incl.
  `kOutOfRange`, applied by the 30 s tick in
  `firmware/thermostat.yaml`, reason recorded in the
  `steer_sensor_reason` global for the R1 steering-status
  text sensor), pinned by `tests/test_steering2.cpp`
  (`steer_b7_*`); 900 s staleness gate unchanged.
  `STATUS-AND-PLAN.md` D12 (plausibility addendum).
- **F-10 — panel runtime statistics persistence.** Stats are
  runtime-only today; persisting them (NVS wear vs usefulness) is
  undecided. `../TODO-PANEL-2026-12-06.md`.
- **Unified nursery steering (proposal, 2026-12-12).** The owner
  proposed dropping the separate Nursery Target number: when
  nursery control is ON, the manual heat/cool setpoints ARE the
  targets (heat 72 → drive to 72 by the nursery sensor; cool 71
  → hold 71), with the on/off offsets still applying around the
  manual setpoint; when OFF, manual setpoints behave as today.
  **Not decided — do not implement until he confirms.**
  `STATUS-AND-PLAN.md` addendum 2026-12-10 → 2026-12-12.
- **D2 — LVGL default theme off.** Saves flash/RAM but changes two
  visible deltas (scrollbar, switch styling); gated on the owner
  accepting both deltas.
- **Honest-board purchase** (panel): the owner decided 2026-12-08 to
  buy a genuine board on principle; the choice between the two
  sourced options is his. Board №2 of the clone pair is unverified
  either way (`PANEL-HARDWARE-AND-DESIGN.md` §1).
- **PCB v2 order** — waits for the owner's word plus the J9 BUS GND
  decision and the DC-DC pin check (`PANEL-HARDWARE-AND-DESIGN.md`
  §5).

## Waiting for the bench (owner's hardware time)

- **Artifact verdict (build 28, 2026-12-11)** — the owner's photo
  showed a garbled band at the diagnostic 40 MHz, closing the
  40-vs-80 question: neither is clean on Dupont wiring. The flush
  path was audited end to end (LVGL wait-before-flush, synchronous
  `tx_param`, one completion callback per band) and carries no
  buffer-reuse race; the corruption is electrical. Build 28 ships
  26.7 MHz + serialized flush + 30 s idle self-healing redraw +
  `[hb]` lcd counters. Bench verdict owed: hammer transitions,
  watch for bands, send the `[hb]` lines (`winfail` must stay 0).
  Raising the clock waits for the final PCB.
- **`[perf]` / `[hb]` logs** — PERF_LOG stays on in the diagnostic
  env until the owner sends the measurement logs; only then does it
  get switched off (`../TODO-PANEL-2026-12-06.md`).
- **B5 — bigger draw buffers (30–40 lines)** — gated on the `[hb]`
  free-RAM log; the buffers are deliberately not raised blind.
- **E1–E6 — the A/B experiment list** from the 2026-12-07 research
  (series resistors, native pins, clock steps, …): all pending bench
  sessions. `../RESEARCH-SPI-80MHZ-2026-12-07.md`.
- **SHT40 NO-ACK** on the aux I2C bus — module or wiring, unresolved
  (`../TODO-PANEL-2026-12-06.md` A1).
- **4605 read retry in a clean session** — static analysis says the
  thermostat serves the table; the one live attempt met silence for
  node-side reasons (`WRITE-4605-SEMANTICS.md` §3.2).
- **No-heat diagnostic (2026-12-12 03:47, OPEN).** HA: nursery
  71.6 °F, target 73 °F, mode Heat, nursery control ON, manual
  pair stuck at 70/74; wall photos: HEAT TO 70 at 03:50, then 72
  at 03:53. The D12 law should have fired at 72.3 and did not.
  Code audit found no provable bug — 70/74 is exactly the idle
  pair for target 72, so the law had not written since the target
  moved to 73. Ranked suspects: (1) Room 1 BLE data older than
  the 900 s staleness gate (law stays silent, HA still shows the
  last temperature); (2) steering write refused by a hub guard;
  (3) node on old firmware (owner confirmed: not flashed).
  Correction (2026-12-15, R1 — proven from ESPHome 2026.10.0
  source): the "reboot turned steering off" hypothesis is weaker
  than first assumed — `RESTORE_DEFAULT_OFF` restores the last
  saved state from flash and defaults to OFF only when nothing
  was ever saved, so a switch left ON comes back ON. Deciding
  checks: Room 1 last-updated time in HA (older than
  15 min confirms suspect 1); node log lines `nursery law: …`,
  `[W][steering]: sensor invalid … ble age …`, `nursery law
  write refused by a hub guard`. The combined node release
  (2026-12-15) adds the deciding evidence: the "Steering Status"
  text sensor (reason on the last tick), the boot line
  `steering = ON/OFF (restore)`, and the "Dump Log" button for
  the last ~100 `steering` / `InfinitESP` lines. Closes only
  when the owner flashes the combined release and confirms a
  heat call.
  `STATUS-AND-PLAN.md` addendum 2026-12-10 → 2026-12-12, and
  the 2026-12-15 combined-release addendum.

## Recently closed work (2026-12-12/13/15)

Recorded so a cold reader knows what landed and what is still
owed on it. Outcomes are NOT recorded here until the work
merges.

- **Combined node release (2026-12-15) — PR #46, not yet
  flashed.** F1–F5 core fixes, B7 nursery-sensor bounds
  (−10…50 °C, node part only), R1 steering-status sensor +
  per-exit logs + boot line, R2 readback-only repeats, R3
  dead-man vs steering exclusion, R4 glued-frame RMW
  validation, R6 `bus_jsonl.uart_id` config guard, R7 log ring
  buffer + "Dump Log" button, R8 PTY/replay shell tests. Suite
  327 tests / 35,374 checks / 0 failed; host scenario all
  checks passed; R8 driver 29/29; ESPHome compile PASS. Panel
  untouched. One OTA flash by the owner after the merge; C1
  closes only when he confirms a live heat call after it.

- **Verify-record fixes (2026-12-16) — PR #50, not yet
  flashed.** Four problems found by an external review of build
  47, all interaction bugs between the R2 verification and the
  writers that use it: (1) a reply could verify a write still
  queued — the drain now marks the verification sent only when
  the frame leaves, and a dropped write disarms it; (2) the R2
  repeat bypassed the write guards — the repeat row must now
  pass R4 validation and the 3 °F deadband; (3) circulation
  could hang on the shared verify record — the tick settles on
  the served row too and a 120 s park timeout clears and
  re-decides; (4) dead-man could count a stale 68/78
  confirmation — the handled check now requires the current
  cached pair to agree. Suite 339 tests / 35,386 checks /
  0 failed (12 new in `tests/test_verify_fixes.cpp`); host
  scenario 39 checks passed (new scenario 5: bus flood, queued
  write, drop disarm, no resurrection); ESPHome compile PASS
  (RAM 76.5%, Flash 73.1%). Panel untouched.
  One OTA flash by the owner after the merge; C1 still closes
  only on a confirmed live heat call after a flash.

- **Temperature-sensor picker in the panel firmware — CLOSED
  2026-12-13 (PR #34).** Owner's decision 2026-12-12: new sensors
  attach with no new build, via indirection — the panel scans BLE
  on screen, the owner taps to select the nursery sensor, the choice
  persists in NVS. Panel firmware only; the headless core node is
  not touched by this change. Bench verification owed: real scan
  vs Room 1/2, pick persistence, Wi-Fi+BLE coexistence, `[hb]`
  headroom; the HA API client for HA-only sensors does not exist
  yet.
- **Furnace stage / flame / blower telemetry in HA — CLOSED
  2026-12-13 (PR #35).** Proven: stage = furnace 0316 byte 0
  (0/1/2, "IDU Heat Stage"); burner = furnace 0306 [5..6]
  02 A8, gated on steady 0305 [11] = 0x78 ("Burner Active");
  blower = 0306 [1..2] RPM / 0316 [4..5] CFM. Stage is the
  accepted stage, not flame proof; the 02 A8 word's internal
  meaning (valve vs flame sensor) is not proven — see
  `docs/HOW-IT-WORKS.md` §5/§12.
- **Test-coverage campaign — CLOSED 2026-12-13 (PR #33).**
  Owner's max-effort order 2026-12-12 ("covered 100%"): a
  coordinator fanned workers out over node core, emulated-bus
  end-to-end, panel logic and boundaries. Baseline: 71 tests /
  836 checks / 0 failed. Merged at 218 tests / 18,437 checks /
  0 failed. Rules: tests append-only; a failing new test is a
  proven bug to report, never a test to weaken or a fix to make
  silently. The combined node release (2026-12-15) grows the
  suite to 327 tests / 35,374 checks / 0 failed.

## Next steps

1. Review the panel build 30 PR and the follow-up for the current
   native FSPI harness and gesture fixes.
2. Verify build 38 at 40 MHz on the panel. Check fast swipes and touches
   that interrupt inertial scrolling, then ordinary taps and both list
   edges. Verify BLE search, room naming and the numeric keyboard
   on-device. Build 36 ran at 40 MHz without visible artifacts on the
   native harness. Build 37 at 80 MHz produced a black display and was
   rolled back.
3. After the panel is verified, take the node review items below one at
   a time. Use the host bus emulator before testing on the live node.

### Node review findings

- **Expire queued writes before transmission.** A 400A or 4605 frame
  can wait through commissioning with an old row. Recheck freshness and
  bus health at send time. Test a queued write, a controller restart,
  and a newer wall change before the queue resumes.
- **Start verification after actual transmission.** Track queued, sent,
  confirmed and expired states. A reply arriving before transmission
  must not acknowledge the write. Verify the intended fields and test
  early replies, mismatches and missing readback.
- **Use monotonic time for the room sensor.** Track the last valid BLE
  sample independently of SNTP and reject implausible readings. Expose
  when steering is unavailable. Decide how to return control to Ion
  without overwriting a newer manual wall change.
- **Invalidate stale Burner Active telemetry.** After a previously
  confirmed ON, loss of either required register must surface as
  unknown or unavailable in Home Assistant. Test recovery as well.
- **Replay recorded bus traffic.** Add commissioning and recovery
  fixtures based on our available captures and the independent
  [Gofinity replay data](https://github.com/bvarner/gofinity/tree/master/replays).
  Keep these tests separate from live equipment.

## Node firmware — known, queued, deliberately untouched

- **4608 slow-poll + cached-Wi-Fi injection — remove.** The slow poll
  reads the thermostat's Wi-Fi table (4608) and the node injects the
  cached credentials into its emulated devices. It was a diagnostic
  aid; it moves the thermostat's Wi-Fi password through the node for
  no remaining benefit. Removal is queued, not done
  (`../TODO-REVIEW-2026-12-05.md` item 1).
- **Stock setters writing 3B02/3B03 without the write-core guards.**
  About 13 stock setters write setpoint tables directly; they are
  unreachable from the YAML (no entities bind them), so the risk is
  latent, not live (item 2).
- **HA package dormant fixes** — the (not installed) HA package has
  four known defects queued for the day it is installed: the
  non-atomic setpoint-pair write, the 23:00 period wrap, vacation
  heat minimum 40 vs the firmware's 50, and the heartbeat design
  conflicting with decision D11 (items 3–6).
- **Furnace watchdog (TODO-14)** — decisions are made (notifications
  only; freeze protection is a separate node and never switches
  heating off by itself); implementation is queued (item 14).
- **BLE-loss steering behaviour** (item 13) and the **4605↔emulator
  mode-encoding discrepancy** (item 17; the core table in
  `../TESTING.md` is the resolution of record) remain open as
  documented.

## Panel firmware — approved or designed, not implemented

- **Accordion submenus** — selections expand inline under the row
  (the ecobee pattern the owner specified); not yet implemented.
- **HaloWatch spring animations** — approved as the motion reference
  (picker feel, transitions, list physics, rolling digits); not
  implemented (`research/HALOWATCH-NOTES.md`).
- **B1 — screen fade transitions** — needs a navigation rework;
  deferred, not forgotten.

## Panel firmware — implemented in code, bench verification pending

- **Wi-Fi provisioning from the panel screen** — implemented
  2026-12-09 (`panel-fw/src/net.cpp`): async scan on the Wi-Fi
  screen, pick a network, password on the panel keyboard,
  credentials only in NVS (namespace `netcfg`); auto-connect on
  boot, wrong-password / not-found states, a failed attempt never
  overwrites the stored working pair. Bench verification pending:
  connect to a real network, the wrong-password case, and the
  free-heap watch — the internal-heap risk was measured on
  2026-12-10 and addressed by the PSRAM allocator fix below.
  **Reset on entering the Wi-Fi screen (bench, PR #20):** black
  screen → reboot → main screen. A read-only audit
  (`WIFI-CRASH-AUDIT-2026-12-09.md` in the working notes) ranked
  the cause as the weather task running a TLS fetch concurrently
  with the entry-triggered scan; brownout remains the alternative
  only a Serial banner can confirm (boot banner `reset reason`:
  4 = panic, 9 = brownout). **Fix (2026-12-09):** a strict radio
  discipline in `net.cpp` per the owner's rule — no network
  operations beyond getting connected while the status is not
  Connected; a weather cycle is issued only from the
  connected-idle state (link up, no scan/connect/restore in
  flight, nothing queued), the 30-minute cadence counts only
  connected time, and a scan/connect requested during a fetch
  queues behind it while the fetch yields at its own checkpoints
  (before the cycle, between its two GETs) — the two radio jobs
  never overlap. The fetch task's stack went 8 KB → 16 KB and
  its stack high-water mark is printed in the `[net] weather:`
  line. **Bench evidence (2026-12-10, PR #21):** the reset still
  recurred on entering Networks, including with a 65 W supply and
  immediately after reboot (power and weather concurrency ruled
  out). The captured Serial log shows `[net] scan started`, then
  `Guru Meditation Error: Core 1 panic'ed (LoadStoreAlignment)`,
  reboot, and `reset reason: 4 (panic)`. The same log exposes the
  mechanism: building the screens consumed internal heap from
  210,972 bytes to 1,488 bytes after the Wi-Fi screen; several
  later screens then built with the heap flat at 1,488 bytes
  (allocations failing), UI-ready free heap was 6,504 bytes, and
  the Wi-Fi screen heartbeat showed ~6,632 bytes, while PSRAM had
  8,274,840 bytes free. LVGL's CLIB allocator was putting the UI
  in internal RAM and starving the radio scan. **Heap fix
  (2026-12-10):** LVGL now uses `LV_STDLIB_CUSTOM` with a
  PSRAM-first core allocator in `panel-fw/src/main.cpp`
  (`heap_caps_*` with `MALLOC_CAP_SPIRAM`, internal RAM only as
  allocation fallback); the display draw buffers remain explicitly
  allocated internal DMA RAM. Bench (build 24): internal free
  heap 233,496 bytes — the heap fix worked, but the scan panic
  recurred with the identical PC and fault address
  (`0x3fcea101`), proving heap exhaustion was a real but separate
  problem. **Root cause, proven 2026-12-10** (full account in
  `FIRMWARE-REVIEW-2026-12-10.md`): our scan-results array was
  named `g_scan`, and the ESP32-S3 ROM linker script pins
  `g_scan = 0x3fcef854` — the Wi-Fi driver's scan state. The
  script assignment silently won over our definition (no linker
  error or warning), so the array physically overlapped driver
  state: every finished scan wrote SSIDs over it, and whatever
  touched the corruption first panicked (heap lock, `String`,
  printf, stack check). Fixed by renaming to `g_wifi_scan_list`;
  `panel-fw/tools/check_rom_symbols.py` now fails the build if
  any project global collides with a ROM-script symbol. Verified
  on the bench board: 31 scans, 0 panics, heap intact; connect,
  password save, weather and reboot auto-connect all clean.
  Remaining watch: `[hb]` heap over several 30-minute weather
  cycles (leak check), and the review's open P0/P1 items —
  the bus-write contract N1/N2 items are closed by the combined
  node release (2026-12-15, F1–F5); the panel W/D items stay
  open — see the review doc; `tests/known_bugs/` holds XFAIL
  tests for the unfixed findings.
- **Units °F/°C + Time toggles (build 28, 2026-12-11)** —
  Settings -> Units is a working °F/°C segmented choice (persisted,
  default °F). Storage stays °F-native; conversion is display-only
  (`panel-fw/src/temp_units.h`); Celsius setpoints step on the
  half-degree grid with exact round-trips (unit-tested). Main and
  standby big digits are whole degrees in both units (the display
  fonts have no '.' glyph); Sensors shows tenths. Time screen:
  source and 12/24-hour are segmented toggles, the manual editor
  sits directly under the source toggle (the owner's "manual does
  nothing" — the editor used to appear below the fold), footnote
  fully visible in Auto. Standby clock lower and bold.
- **Standby clock + Time settings (build 26, 2026-12-11)** — the
  lock screen shows a real clock. Auto (default): SNTP
  (pool.ntp.org, hourly) runs only while Connected with no
  scan/connect/fetch in flight; the timezone comes from the
  ZIP code (Open-Meteo geocode IANA zone, persisted beside the
  ZIP; the one shared ZIP drives weather and timezone, editable
  from Weather or Settings -> Time). No ZIP -> no zone -> the
  clock stays "--:--". Unknown IANA zones fall back to the
  forecast's fixed UTC offset (no DST shift — off by an hour
  after a transition until the zone joins the table in
  `panel-fw/src/clock_fmt.h`). Manual: set by hand in
  Settings -> Time; no DST shift, lost on power loss.
  12-hour (default, AM/PM on the lock screen) or 24-hour.
  This gives the panel wall time; the schedule/profile
  switching engine that would consume it is still NOT
  implemented (profiles remain display-only).
- **Weather by ZIP (Open-Meteo)** — implemented with the same
  build: ZIP in NVS, geocoding + forecast, no API key, refresh
  every 30 min while connected; the Weather screen and the main
  screen's weather slot show the result. Bench verification
  pending together with Wi-Fi.

## Process state

- The node carries December fixes in the tree (crash `88c4068`,
  fan ownership `b0cedd2`, nursery switch-off reset PR #23,
  nursery offsets PR #29, node version PR #31, furnace
  telemetry PR #35, and the combined node release of
  2026-12-15: F1–F5, B7 node, R1–R4, R6–R8) that are **not
  flashed** — the owner plans to flash by OTA (one flash for
  the whole combined release), as always on his word. Until
  then the live node runs an older build; that is suspect 3 in
  the 2026-12-12 no-heat diagnostic above.
- Failover (the node taking over if the Ion dies) is designed, not
  written: parameters in `STATUS-AND-PLAN.md` §7; the phase-7 shadow
  build does not exist yet.
