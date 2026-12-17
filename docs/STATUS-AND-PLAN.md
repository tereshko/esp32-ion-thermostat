# Project status, decisions and plan

Status as of **2026-11-26 (end of day)**; addendum below brings it to
**2026-12-09**. This page is the newcomer's
orientation: where the project has been, why it took the turns it took,
where it stands right now, and what happens next. Engineering detail
lives in the linked documents; this page carries no new claims of its
own.

---

## Addendum — 2026-12-01 → 2026-12-09

Four statements in the 2026-11-26 text below are superseded:

1. **"The mode byte is still unidentified" (§3, §10) — resolved
   2026-12-01.** The mode lives in table 4605, row byte 8 (field-store
   offset 0x14; 0 auto / 1 heat / 2 cool / 3 off / 4 fan-only). The
   node writes it by full 35-byte read-modify-write; all four values
   were verified live against wall photos the same day (fan-only not
   tested live). Full write semantics: `WRITE-4605-SEMANTICS.md`;
   the live test: `../TESTING.md`.
2. **The D6 power question (§3, `HARDWARE-AND-POWER.md` §2.6) —
   resolved as a rule, not as fitted hardware.** The approved design
   is the isolated Mornsun chain (1 A slow-blow fuse → KBP210 bridge
   → 470 µF → URB4805). **Correction (owner, 2026-12-15): the node
   is powered over USB; there is no bus power.** The earlier claim
   that the chain was fitted and the node had run on bus power since
   2026-11-30 was wrong; whether the chain was ever built or
   connected is unrecorded.
3. **Node state since 2026-11-30:** the unified build is in service
   (10 template setpoints in HA, OAT from the outdoor unit, Room 1/2
   steering live). Two December fixes are in the tree but **not
   flashed**: the `rx_hex_log_` crash fix (`88c4068`, crash of
   2026-12-01 16:44) and the fan-ownership fix (`b0cedd2`,
   2026-12-07). Flashing waits for the owner's word.
4. **A second device exists now: the wall panel** (`panel-fw/`,
   PlatformIO/Arduino, portrait 320×480, 22 screens), developed
   through PR #2–#17 in December. Its hardware, design system and
   the SPI investigation live in `PANEL-HARDWARE-AND-DESIGN.md`; the
   PR-by-PR record is `HISTORY.md`; all open items are indexed in
   `OPEN-ITEMS.md`.

## Addendum — 2026-12-10 → 2026-12-12

- **PR #23 (merge `6411e60`, 2026-12-10) — mode-aware switch-off
  reset for nursery control.** Turning the Nursery Temperature
  Control switch off now writes the manual setpoint(s) back from
  the nursery target once, mode-aware (Heat: heat = target only;
  Cool: cool = target only; Auto/Off/Fan Only or unknown/stale
  mode: pair target / target + 3). One-shot, no retry; single-side
  writes are exempt from the write-core deadband guard only. Full
  rule in the D12 addendum below. The live node has **not** been
  flashed with it yet.
- **PR #29 (merge `300b4ba`, 2026-12-12) — nursery hysteresis
  offsets as HA numbers.** See the D12 thresholds addendum below
  (defaults 0.7 / 0.3, unchanged behaviour until moved). The live
  node has **not** been flashed with it yet.
- **PR #30 (merge `e7a2f2e`, 2026-12-12) — Home Assistant
  documentation.** `docs/HOME-ASSISTANT.md` + the Mushroom
  dashboard (`home-assistant/ha-dashboard-mushroom.yaml`, copied
  verbatim). It records a live-vs-repo entity-ID mismatch that
  matters for every future HA edit: live control entities use the
  `korridor_diy_thermostat_*` prefix (the repo YAML predicts
  `diy_thermostat_*`), and the live nursery target is
  `..._nursery_target_degf` (ESPHome 2026.10.0 slugifies the same
  name to `..._nursery_target_f`); the HA package
  (`firmware/home-assistant.yaml`) uses `diy_thermostat_*` and
  needs adapting before install.
- **PR #31 (merge `7e29e80`, 2026-12-12) — node firmware version
  in HA.** Single constant `infinitesp_core::kNodeFwVersion`
  (now 46), bumped per node PR — the node's counterpart of
  `PANEL_FW_BUILD`. Exposed as a diagnostic text sensor "Node
  Firmware Version" (`node-fw build 31`) and printed in the boot
  log, so the build the live node runs is visible in HA. The
  live node has **not** been flashed with it yet; the owner
  plans to flash PR #29–#31 by OTA the next day.
- **No-heat incident, 2026-12-12 03:47 (open diagnostic item).**
  HA showed nursery 71.6 °F, target 73 °F, mode Heat, nursery
  control ON, manual pair stuck at 70/74 — the furnace did not
  start, although the D12 law should have fired (heat starts at
  target − 0.7 = 72.3). Wall photos the same night: HEAT TO 70
  at 03:50 (room 70), then HEAT TO 72 at 03:53 (room 71). Audit
  of the firing path found **no code bug provable**: the law,
  the tick, the switch gating and the write-core guards all
  check out in the tree. The telling clue: 70/74 is exactly the
  idle pair for target **72** — the law had not written since
  the target moved to 73. Ranked suspects: (1) BLE sensor data
  older than the 900 s staleness gate — the law then stays
  silent while HA still shows the last temperature; (2) a
  steering write refused by a hub guard (rate limit, stale row
  cache, bus health); (3) the node running old firmware (the
  owner confirmed he had not flashed). Deciding checks: the
  Room 1 entity's last-updated time in HA (older than 15 min
  confirms suspect 1 with no console needed), and the node log
  lines `nursery law: …` / `[W][steering]: sensor invalid …
  ble age …` / `nursery law write refused by a hub guard`.
  Correction (2026-12-15, R1 — proven from ESPHome 2026.10.0
  source): the "reboot turned steering off" hypothesis is
  weaker than first assumed — `RESTORE_DEFAULT_OFF` restores
  the last saved state from flash and defaults to OFF only when
  nothing was ever saved, so a switch left ON comes back ON; it
  does not mean "stays off after every reboot". The combined
  release (2026-12-15) adds the deciding evidence instead of
  another hypothesis: the "Steering Status" text sensor shows
  the reason on the last tick, the boot log states
  `steering = ON/OFF (restore)`, and the "Dump Log" button
  replays the last ~100 `steering` / `InfinitESP` lines after
  the fact. Stays open in `OPEN-ITEMS.md` until the owner
  flashes the combined release and confirms a heat call.
  Detail: `OPEN-ITEMS.md`.
- **Unified nursery steering — PROPOSAL, awaiting the owner's
  go (2026-12-12, not decided).** The owner proposed dropping
  the separate Nursery Target number: when nursery control is
  ON, the manual heat/cool setpoints ARE the targets (set heat
  72 → the law drives the house to 72 by the nursery sensor;
  set cool 71 → it holds 71); the on/off offsets still apply
  around the manual setpoint. When control is OFF, manual
  setpoints behave as today (wall manual). Recorded in
  `OPEN-ITEMS.md`; do not implement until he confirms.
- **Temperature-sensor architecture — DECIDED 2026-12-12: new
  sensors attach with no new build; the work goes into the UI
  panel firmware only.** The design is indirection: firmware
  reads one stable source and the physical sensor behind it is
  chosen at runtime. For the panel that means an on-screen BLE
  scan → tap-to-select → stored in NVS (implemented in PR #34;
  bench verification owed). The headless core node is **not**
  touched by this change.
- **Furnace stage / flame / blower telemetry in HA — RESOLVED
  2026-12-13 (PR #35).** The owner asked whether HA can show
  which heat stage runs and whether gas is burning vs the
  blower only moving already-heated air. Proven against
  captures, three heat calls: heat stage is furnace 0316 byte
  0 (0/1/2, already exposed as "IDU Heat Stage"); the burner
  state is furnace 0306 bytes [5..6] (02 A8 burning, 00 C8
  otherwise), gated on the steady-state 0305 marker [11] =
  0x78 — the gate suppresses the power-up default word, which
  reads 02 A8 for minutes after a power-up with no burner. New
  entity "Burner Active" (`binary_sensor.diy_thermostat_burner_active`,
  live `binary_sensor.korridor_diy_thermostat_burner_active`);
  stage is the accepted stage, not flame proof — the two
  disagree for ~1 min at ignition. Honest limit: whether the
  02 A8 word tracks the gas valve, the flame sensor, or the
  heat-exchanger state inside the board is not proven, so the
  sensor is named for the observable. Detail:
  `docs/HOW-IT-WORKS.md` §5/§12; decoders pinned by
  `tests/test_furnace_state.cpp` and the host scenario.
- **Test-coverage campaign — CLOSED 2026-12-13 (PR #33,
  owner's max-effort order, 2026-12-12).** A coordinator fanned
  workers out over the whole tree (node core, emulated-bus
  end-to-end, panel logic, boundaries). Baseline at campaign start:
  **71 tests / 836 checks / 0 failed** (verified by a full
  suite run 2026-12-12); merged at 218 tests / 18,437 checks /
  0 failed. Rules stand: tests are append-only; a
  failing new test is a proven bug to report, never a test to
  weaken or a fix to make silently. The combined release
  (2026-12-15) grows the suite to 327 tests / 35,374 checks /
  0 failed (see the 2026-12-15 addendum below).

## Addendum — 2026-12-13

- **PR #34 (merge `35231c4`, 2026-12-13) — panel BLE sensor
  picker.** UI firmware only, node untouched, no
  `PANEL_FW_BUILD` bump. Panel had no BLE/HA link; now an ATC1441
  parser, NimBLE scan manager and a Settings → Sensors → "Room
  sensors" picker (tap Nursery/Bedroom → tap a discovered sensor
  → stored in NVS). Still owed: bench verification (real scan vs
  Room 1/2, pick persistence, Wi-Fi+BLE coexistence, headroom);
  the HA API client for HA-only sensors does not exist yet.
- **PR #35 (2026-12-13) — furnace operating-state telemetry
  for the headless node.** See the resolved item above: new
  "Burner Active" binary sensor + the already-spawned "IDU Heat
  Stage" / "Blower RPM" / "Airflow CFM" sensors named as the
  answer set. `kNodeFwVersion` 31 → 35. Unit suite 238 tests /
  18,519 checks / 0 failed; host scenario 21 checks passed
  (idle / burning / commissioning). The live node has **not**
  been flashed with it yet.
- **R6 config guard (combined release, 2026-12-15; upstream
  #60) — `bus_jsonl.uart_id` must not be the RS-485 bus UART.**
  A JSONL tap on the bus UART would write JSON lines onto the
  live bus and eat bus RX bytes. The guard is two layers:
  (1) config time — `FINAL_VALIDATE_SCHEMA` in
  `firmware/components/bus_jsonl/__init__.py` compares the tap's
  `uart_id` against every `infinitesp` hub's `uart_id` and fails
  validation with a plain-language error before any flash;
  (2) boot time — codegen hands the tap the hub's bus UART
  pointer (`InfinitESPComponent::get_bus_uart()`), and
  `BusJsonlComponent::setup()` logs a fatal error and leaves the
  tap inert (no TX, no RX drain) if the two UARTs are the same
  object. The reference config keeps the tap on `jsonl_uart`
  (port 2373) and the hub on `bus_uart`. Tests:
  `tests/test_bus_jsonl_guard.py`.

## Addendum — 2026-12-15 (combined node release)

One release, one OTA flash (owner's order, 2026-12-15: "давай
все вместе сделаем — все проверим тогда и разово зальем").
Node firmware only — `panel-fw/` untouched, no `PANEL_FW_BUILD`
bump, no HA package change. `kNodeFwVersion` bumped once, to
46 (this PR, #46). Verified end to end from the
assembled tree: unit suite **327 tests / 35,374 checks / 0
failed**, host scenario all checks passed, R8 replay driver
29/29, ESPHome 2026.10.0 compile PASS. The live node has **not**
been flashed with it yet.

- **F1–F5 core fixes (external review, registry C1–C27).**
  F1: only exact 35-byte rows are written (short → refused,
  long → refused). F2: 64-bit monotonic timestamps (the 32-bit
  `millis()` stamps made stale rows look fresh after 49.7
  days). F3: guards re-verdicted at TX (queue age ≤30 s, bus
  health). F4: no 5-miss poll exemption — a base row is never
  discarded for missed polls. F5: diagnostic `REG?` never
  interrupts an in-progress poll or write. The two F1 test
  replacements (short rows are now *refused*, overlong rows
  *refused*) are spec changes, approved by the owner as part
  of this package — not weakenings. Pinned by
  `tests/test_core_fixes.cpp` and the `test_write_guards.cpp`
  replacements.
- **B7 node (owner's decision, 2026-12-15 — CLOSED):** BLE
  readings outside −10…50 °C are discarded; the law stays
  silent exactly as if there were no temperature. See the
  plausibility addendum in §6 (D12). The panel fallback
  (onboard SHT40 + on-screen "sensor unavailable") is ON HOLD —
  the owner said 2026-12-15 "Пока панель не трогай", he has
  local changes in his panel working copy. Do not implement
  until he says so.
- **R1 steering visibility:** diagnostic text sensor "Steering
  Status" (`text_sensor.diy_thermostat_steering_status`, live
  `korridor_…`) published from the 30 s tick on every exit
  path — `ok` / `off` / `NaN` / `clock unsynced` /
  `BLE stale N s` / `BLE out of range` / `row cache stale` /
  `write refused` — a log line on every early return, and a
  boot line `steering = ON/OFF (restore)` reading the actual
  switch state (priority −100, runs last). Correction proven
  from ESPHome 2026.10.0 source: `RESTORE_DEFAULT_OFF` restores
  the last saved state from flash and defaults to OFF only when
  nothing was ever saved — a switch left ON comes back ON.
  The repo's old claim ("after any reboot every feature stays
  off") is corrected in `firmware/thermostat.yaml` and
  `docs/HOME-ASSISTANT.md`; the C1 "reboot turned steering off"
  hypothesis is weaker than first assumed. Pinned by
  `tests/test_steering2.cpp`.
- **R2 readback repeats:** a 400A/4605 row write goes out
  exactly once; it is repeated only when the next poll reply
  does not contain the written bytes (VERIFY MISMATCH), at
  most once per 45 s per row, and the verification compares
  only the bytes the write changed. Fan-circulation ownership
  and the dead-man "handled" flag settle only on a verified
  read-back, never on a queued write. Pinned by
  `tests/test_verify_repeat.cpp` and the host scenario.
- **R3 dead-man vs steering:** while nursery steering is live
  (switch on, sensor reading usable) the dead-man stands down
  and does not write the baseline pair 68/78 — steering owns
  the pair. Standing down does not spend the once-per-outage
  shot, so a sensor that goes stale later still gets a rescue;
  when steering is off or its sensor is unusable, the dead-man
  writes as before. The rule is the pure-core decision
  `infinitesp_core::deadman_may_write`, consulted by the 60 s
  dead-man tick. Pinned by `tests/test_deadman_steering.cpp`
  and the `regr_deadman_steering_*` model tests.
- **R4 RMW validation:** see the validation addendum in §6
  (D12). Pinned by `tests/test_rmw_validation.cpp`.
- **R7 log ring buffer + "Dump log":** the last 100
  `steering` / `InfinitESP` log lines sit in a fixed RAM ring
  (100 × 120 bytes, worst case 12,008 bytes ≈ 11.7 KiB — RAM
  86.0% at PR #46, up from 66.7%; the ring was the whole delta.
  Halved from 200 lines to 100 on the owner's word, 2026-12-15,
  after RAM hit 86.1%; RAM 76.5% after the halving.) The diagnostic button "Dump Log"
  (`button.diy_thermostat_dump_log`, live `korridor_…`)
  replays the ring to the ESPHome log, oldest first. Lines
  logged before `setup()` runs are not captured; the dump
  never feeds itself. Pinned by `tests/test_log_ring.cpp`.
  Live proof still owed: press the button on the flashed node
  and read the dump in the console.
- **R8 PTY/replay shell tests:** `tests/host/run_host_tests_r8.py`
  + `tests/host/run_r8.sh` drive the unmodified component over
  a PTY against the JSONL corpus: row writes go out exactly
  once (no blind retransmit — phases A/B/C were rewritten at
  assembly when R2 removed the 3× retransmit for row writes;
  the repeat-on-mismatch half of R2 is pinned by the host
  scenario, not here), ACK is a no-op for row writes, queue
  order with no head-of-line block, 90 s cache gate, 645-frame
  replay with no CRC failures. Not reachable on host: the 900 s
  stale-BLE boundary and the unsynced-clock gate (both live in
  YAML lambdas), millis wrap, and the deferred 10 s manual-row
  write without a host trigger.
- **Not in this release:** unified steering (proposal, awaiting
  the owner's confirmation); security A1/R2 (owner-deferred);
  the `sam_ascii` UART guard (same risk class as R6, not
  guarded — a follow-up); the B7 panel fallback (on hold);
  the HA package. C1 stays open until the owner flashes this
  release and confirms a live heat call.

## Addendum — 2026-12-16 (verify-record fixes, PR #50)

Four problems in write confirmation and failure handling, found
by an external review of build 47 on main (683607e) and confirmed
against the code before fixing. All four are interaction bugs:
each mechanism passed its own tests, but the seams between them
were never tested. Node firmware only — `panel-fw/` untouched,
no `PANEL_FW_BUILD` bump, no HA package change, no new entities.
`kNodeFwVersion` 47 → 48. Verified end to end from the assembled
tree: unit suite **339 tests / 35,386 checks / 0 failed** (12 new
in `tests/test_verify_fixes.cpp`), ESPHome 2026.10.0 compile PASS
(RAM 76.5%, Flash 73.1%). Host scenario: 39 checks passed,
including new scenario 5 (bus flood — 2,563 flood frames in the
final run — queued write, drop disarm, no resurrection). The
first scenario-5 run flaked 5 checks: scheduling jitter opened
a >50 ms gap in the 20 ms flood and the drain fired through it
once; the cadence was tightened to ~15 ms and the scenario then
went green three runs in a row. The
live node has **not** been flashed with it yet — one OTA flash by
the owner after the merge; C1 still closes only on a confirmed
live heat call after a flash.

- **Issue 1 [P1] — a reply could verify a write still queued.**
  The verification armed at enqueue, but `send_write_frame_` only
  queues — the frame leaves from `loop()`'s retransmit drain,
  behind the bus-idle gate and the install holdoff, up to 180 s
  later. The reply handler judged the FIRST 400A/4605 reply after
  arming, which answers an earlier poll, not the write. And when
  the TX-time verdict dropped a queued write, the verification
  stayed armed — the next reply "verified" a dropped write, or
  resurrected it with a repeat. Fix: the drain marks the armed
  verification sent (`comfort_verify_sent_` /
  `sysctrl_verify_sent_`) only when the frame on the wire IS the
  armed row, the reply handler judges replies only once that
  flag is set, and a dropped frame disarms its verification
  (`disarm_verify_for_dropped_`). `comfort_verify_pending()` still
  means "queued or sent, awaiting read-back" — the circulation
  tick relies on it right after queueing. Pinned by host scenario
  5: a bus flood holds a pair write queued while replies serve
  the armed pair (no "verified" may log), then the stale write
  is dropped and disarmed, and no frame may follow.
- **Issue 2 [P1] — the R2 repeat bypassed the write guards.**
  The repeat re-asserted the written bytes on top of the served
  row, checking only length — skipping ranges, R4 row validation
  and the 3 °F deadband. A single-byte write repeated onto a row
  whose other setpoint moved at the wall could create a pair the
  normal path refuses. Fix: the repeat row must pass
  `infinitesp_core::verify_repeat_row_ok` (R4 + deadband on the
  pair the repeat creates, unless the mask does not touch the pair
  or the original write was deadband-exempt — the flag rides in
  the verify record); the 4605 repeat must pass
  `sysctrl_row_valid_for_rmw`. A repeat that fails is refused and
  the verification disarmed, loudly logged; the steering tick
  re-issues from fresh cache on its next cycle. Pinned by
  `tests/test_verify_fixes.cpp` (wall-moved-cool case 74/75
  refused, pair-write/fan-only/exempt cases pass, glued and
  bad-setpoint rows refused).
- **Issue 3 [P1] — circulation could hang waiting for LOW/AUTO.**
  All 400A writes share ONE verify record, so a steering pair
  write overwrites the fan write's verification — and the tick
  parked in `circ_pending_action` with no timeout, returning
  early forever. Fix: the tick settles on EITHER the verify
  record OR the served row — the cached fan byte counts only
  when a real poll reply refreshed the row after the write was
  parked (`get_comfort_cache_age_ms()`; the write-through store
  does not stamp freshness, so a refresh after parking proves
  the wall serves the byte) — and a park older than 120 s is
  cleared with a WARN and the machine re-decides next tick.
  Park time rides in the new RAM-only global
  `circ_pending_since` (SNTP epoch seconds, like the rest of
  the tick). The getter already existed; no new hub getter was
  needed.
- **Issue 4 [P2] — dead-man could count a stale 68/78
  confirmation.** `comfort_pair_verified` reads the LAST
  completed verification, which never expires while no new write
  arms — so after the pair left the band again (wall moved it,
  refused/no-op write), the old confirmation marked the outage
  handled with no new write. Fix: the tick checks
  `comfort_verify_armed_for(4, 68, 78)` FIRST (a write in flight
  must wait), and the handled condition is now the verification
  AND the current cached pair (`sh == 68 && sc == 78`). The
  early in-band exit and the R3 steering stand-down are
  unchanged.

Why these slipped through (owner's question, 2026-12-16): each
mechanism passed its own tests; the suite pins behavior, not
cross-cutting invariants — no test said "every frame on the wire
passes the guard chain" or "a verification must not be consumed
by a reply that arrived before the write was sent". The YAML
ticks (circulation, dead-man) live in `thermostat.yaml` lambdas
and are not host-testable; issues 3–4 live exactly there and in
the component↔YAML seam. The combined PR #46 release (14
workers, ~2 hours, 34 files) reviewed each item in isolation,
not the interactions. The lesson is recorded, not just the fix:
new mechanisms need a test at the seam, not only at the unit.

### Panel decisions (D13+, December 2026)

The node decisions D1–D12 stand below (§6). The panel added its own:

- **D13 — the panel copies the current ecobee UI**, black `#000000`
  background, accent `#1668DC`, tokens measured from daylight /
  official sources only (the night-photo blue was a phone artifact).
  `research/ECOBEE-DESIGN-TOKENS.md`.
- **D14 — the UI is frozen** (2026-12-08, amended 2026-12-09): a
  closed font set, stacked two-line rows, toggle rows single-line,
  no scrolling text anywhere (Wi-Fi names clip — the one exception),
  steppers everywhere except the Voice volume slider. The standing
  text is the header of `panel-fw/include/theme.h`.
- **D15 — panel builds ship in batches, only on the owner's word**,
  and the delivering agent verifies every build by eye on rendered
  frames before handing it over.
- **D16 — the Comfort profile is derived, not stored** (PR #17):
  derivation order and the two-way Comfort↔System-Mode coupling are
  in `PANEL-HARDWARE-AND-DESIGN.md` §8.
- **D17 — security hardening (keys/OTA/AP passwords) is deferred by
  the owner** (2026-12-08) and must not be implemented until he
  reopens it. `OPEN-ITEMS.md`.

System under work: ICP Ion SYST0101CW wall control (firmware v4.79)
on the proprietary RS-485 bus of a Heil G80CTL1352422A furnace
(0x44) and a Heil HVA960GKA inverter outdoor unit (0x53), with an
ESP32 node and Home Assistant alongside.

---

## 1. Timeline

### Phase 1 — passive mirror (2026-10-27 → 2026-10-29, closed)

- 2026-10-27: phase-1 kit assembled (stock InfinitESP on a classic
  ESP32 DevKit + MAX13487E RS-485 module on an HW-451 carrier) and
  the first BLE room sensor (LYWSD03MMC) reflashed to ATC firmware.
- 2026-10-28: first bus connection produced an `INDOOR UNIT
  COMMUNICATION FAULT` at the wall. Root cause found the same day:
  all ESP-side wires sat in the HW-451's black (G) pin row instead
  of the blue (S) signal row, so the module held the bus down.
  Lesson recorded: bench-check A–B ≈ 0 V at rest before any bus
  landing.
- 2026-10-29: wires reseated correctly, bus heard from the first
  attempt, live telemetry in Home Assistant. A full reference
  capture archive was recorded across all modes (~17,600 frames:
  cold start, idle, fan-only, cool, heat staircase) — the corpus
  every later stage works from (`docs/THERMOSTAT-PROTOCOL-MAP.md`,
  `docs/evidence/`).

### Phase 2 — SAM registration attempt (2026-10-29, closed as impossible)

- The node ran as a SAM at 0x92; the Ion answered its identity probe
  and exchanged tables with it, but the acceptance test failed: SAM
  setpoint writes reached the bus and were ignored, `3B02`/`3B03`
  reads were served all zeros, and the SAM never appeared in the
  Ion's equipment summary.
- Three registration triggers were tried and all failed: whole-system
  breaker restart, FULL INSTALLATION from the service menu, and a
  thermostat-only reseat.
- Same-day research (`SAM-REGISTRATION-RESEARCH`) closed the path:
  the ICP installation manual's commissioning sequence has no
  "Searching for SAM Module" step at all (the Carrier manual on the
  same platform has one), and no SAM handshake traffic ever appears
  in any capture. A later firmware-image check refined the verdict:
  the SAM code **is** present in the Ion's image (strings, step
  table) but is never launched — the gate is runtime device-resident
  data, not the image. A factory reset was considered and rejected:
  it would rerun the same search while wiping all control settings.

### Direct-write discovery — control via table 400A (2026-10-29 → 2026-10-30)

- The InfinitESP author (upstream issue #61) pointed at the path he
  had used years earlier: direct writes into a 4xxx thermostat
  register. Analysis (`DIRECT-WRITE-RESEARCH`) identified the
  register as **400A**, the zone-1 comfort row: 35 bytes, five
  activities × 7 bytes; the manual activity's heat byte is 28, cool
  byte is 29, fan byte is 30.
- 2026-10-30: live test at the wall, **PASS** — the Ion stores
  foreign 400A writes from the unregistered SAM slot and consults
  the manual entry live (criteria 6a/6b pass, 6c partial). Control
  does not require SAM registration; it requires the wall to be
  sitting in its Touch-N-Go Manual entry (see the decisions log).

### Phase 3 — production control (2026-11-03 → 2026-11-24, in service)

- 2026-11-03: `phase3-control` flashed and validated the same day.
  Home Assistant owned the manual heat/cool pair through a guarded
  write-core (full-row read-modify-write, func 0x0C, up to 3
  transmissions 4 s apart). Final lived state: wall on Touch-N-Go
  Manual, mode Heat, pair 70/73 °F.
- The stock upstream climate component rode along in this build —
  unaudited. That mattered later (2026-11-24).

### Phase 4 — sensor steering + fan circulation (built 2026-11-03, never separately validated)

- Built the same day as phase 3: steering by the nursery BLE sensor
  (wall setpoint = room target + wall−room offset, clamp ±6 °F,
  anticipatory shutoff episodes) and hourly fan circulation via
  byte 30. Delivered as a kit; it received no separate live
  validation cycle, and its features were later rewritten onto
  audited inputs inside phase 5. Byte 30 (fan) has still never been
  live-tested as a write.

### Panel track (2026-11-17 → 2026-11-20, hardware complete)

- 2026-11-17: wall-panel design settled (ecobee-style UI, 480×320,
  LVGL on ESPHome): PIN lock — yes; temperature reference selectable
  (any of three sensors or their average); time-of-day profiles
  instead of Smart Home/Away; a furnace watchdog (call without
  temperature rise → alert, then full Off, manual reset only);
  eco+ — no; music — no; VOC sensor — not buying; the panel must
  work autonomously without Home Assistant.
- The panel parts set was ordered on the night of **2026-11-12**
  (3.5″ ST7796U+FT6336U display, TSL2591, SHT40, LD2410C, SPH0645
  microphone, MAX98357A, speakers, sockets/terminals/wire, second
  LYWSD03MMC); only the carrier bits and the S3 boards followed on
  2026-11-17/18.
- Platform decision: **ESP32-S3 N16R8** (the P4 option was closed);
  two GlobalGo ESP32-S3-DevKitC-1 N16R8 boards were ordered
  2026-11-18 and **delivered by 2026-11-26** (see §3).
- 2026-11-20: bench layout for the MB-102 breadboard and a bench-test
  firmware were delivered; bench assembly status is not confirmed
  in the project records.

### Incident and Phase 5 — the hardened build (2026-11-24)

- ~13:22 ET: setting a value from the HA climate card "House"
  produced `INDOOR UNIT COMMUNICATION FAULT` at the wall and the
  outdoor temperature went to "---". Full audit the same day found
  two independent causes:
  1. The stock climate component in phase 3 had **6+ live write
     paths** into the dead SAM mirror (frames 3B02/3B03/3B04),
     auto-spawned entities and unauthenticated console setters —
     and its card had never displayed live data at all (the 70 °F
     shown was a boot seed; the Ion serves an unregistered SAM
     zeros).
  2. During the power hookup, the white wire (C) had been taken off
     the RS-485 module and given only to the power converter,
     leaving the module without the bus common. Separately, the
     converter itself — an XWST XW-AC24-DC5-DC — proved to be a
     **non-isolated** buck: its output negative is tied to its
     input, which shorted C to D through the bridge and blew the
     furnace board fuse. The fuse was replaced and the furnace
     restarted; the node was disconnected from the furnace
     entirely and went back to USB power.
- **Phase 5** was built the same day as the answer: no climate
  component at all; ten template numbers (heat/cool × 5
  activities); one write-core for every write, behind a bus-health
  gate (a real thermostat reply within 60 s) and a global 10 s
  rate limit; steering rewritten in feedback form on the BLE
  sensor. Status: built, **not compiled, not flashed** — by the
  standing rule, power/wiring and a clean bus come first.

### Firmware reverse engineering (2026-10-30 → 2026-11-26)

- The Ion's update image (v4.79) was decoded in Ghidra (Renesas
  SH-2A / SH7269, big-endian, load base 0x18040000). Stage A
  (2026-10-30) established that the official Carrier image is
  **byte-identical** to the ICP image — one universal image, so
  "flash the Carrier firmware to get SAM" is moot.
- Stages B–Y, AA and the Series C analysis followed through
  November, closing among other things: the demand formula
  (verified against an emulator, 10/10), the staging hysteresis
  (stage 2 above ×1.25 of threshold, stage 1 at ×0.25, drop at
  ×0.01, no timers), the CFM law and its floor, the mode word
  (CD7D: 1 = HEAT, 2 = COOL, 3 = AUTO), the frame builder and CRC
  routine, the boot/commissioning script, the SAM surface, and the
  fact that **all compressor/furnace protections and timers live
  in the equipment boards, not in the thermostat** (furnace:
  15 s prepurge, 17 s igniter, up to 4 trials → 3 h lockout;
  outdoor unit: 3.5 min anti-short-cycle, ~2 min standby after the
  last valid message).
- Version diffing across all 16 official Series B images
  (2.40…4.79) showed the coil parameter for this installation's
  evaporator (EN(A,D)4X61 → 1.69) — and every other catalog
  parameter — never changed in any release.
- 2026-11-26: an independent 20-agent verification fleet
  re-derived the load-bearing claims from the primary artifacts.
  The corpus held; a register of corrections was folded back into
  the map and the emulator spec (all listed in
  `docs/THERMOSTAT-PROTOCOL-MAP.md`, verification corrections
  V-1…V-9, and `docs/EMULATOR-SPEC.md`).
- The thermostat-algorithms research (what real thermostats do that
  this node doesn't) was compiled the same day; everything in it
  that works without room sensors became phase 6.

### Phase 6 — sensorless autonomy (built 2026-11-26; flashed and validated 2026-11-30)

- On top of phase 5, unchanged write-core: an SNTP clock next to
  the HA clock; an HA heartbeat (epoch written every 5 min); a
  **dead-man return** — if the heartbeat is older than the limit
  (default 6 h) and the manual pair sits outside the safe band
  (heat 60–72, cool 74–85), write the baseline pair 68/78 once per
  outage; fan circulation with real-call minutes credited against
  the hourly budget.
- HA package: Day/Evening/Night profiles (starts 10:00 / 17:30 /
  00:00), hold modes (Schedule / Temporary / Permanent / Vacation,
  vacation pair 55/85), node-offline alert (> 1 h), filter reminder
  by real blower hours (default 1000 h).
- Deliberately excluded (they need room sensors): optimum start,
  occupancy setback, multi-sensor averaging, humidity overcool,
  freeze monitoring. Status: the node firmware was flashed over
  OTA and validated live on 2026-11-30 (clean bus, all ten
  setpoint numbers live in HA, both BLE room sensors reporting,
  console OAT fixed to the ODU source the same day). The **HA
  package is not installed** — see D10.

### Publication (2026-11-26)

- The knowledge base and the firmware were published as a public
  GitHub repository (MIT): the distilled guide, the full protocol
  map and emulator spec, the firmware-analysis stages and both
  audits, the 20-report verification corpus, capture-derived
  evidence exhibits (raw captures are not published — they are a
  timeline of the house's life), and the unified node firmware.
  Published copies are scrubbed: home-network addresses, sensor
  MACs and equipment serial identifiers are placeholders/masked.

---

## 2. Decisions log

**D1. The Ion stays the master; the ESP is a smart layer, never a
direct actuator.** The ESP never touches gas or fan directly — it
only moves setpoints. All equipment protections live in the
furnace/ODU boards and keep working whatever the node does.
*(Architecture, from the start of the project.)*

**D2. The SAM path is closed.** Three registration triggers failed;
the ICP commissioning sequence contains no SAM search step; the
Ion serves an unregistered SAM all-zero 3B02/3B03 and silently
ignores its writes. The SAM code exists in the firmware image but
is gated by runtime data, so no bus-side action can enable it.
Factory reset rejected (same search, all settings wiped).
*(2026-10-29; `SAM-REGISTRATION-RESEARCH`.)*

**D3. Control goes through table 400A, not through the SAM
mirror.** A full-row write (func 0x0C) from the SAM slot is
honoured by the unregistered thermostat — proven live 2026-10-30.
The manual activity's bytes are 28 (heat) / 29 (cool) / 30 (fan).
*(2026-10-30; `400A-TEST-RESULT`.)*

**D4. Operating contract: the wall lives on Touch-N-Go Manual.**
The manual slot is re-seeded from the active profile whenever the
user enters manual mode or the profile changes, so HA's writes
only stick while Manual is active; while Manual *is* active it
survives mode switches (Off→Heat→Cool). HA owns the manual pair;
schedule profiles are never written by the node. A consequence:
there is still no remote Off — stopping heat remotely means
setting Manual Heat to 50 (cool symmetrically to 99) until the
mode byte is found (test T-4 below).
*(Decision 2026-10-30; validated 2026-11-03.)*

**D5. One write-core, no stock climate component.** After the
2026-11-24 audit showed 6+ unaudited write paths in the stock
component, phase 5 removed the climate component entirely. Every
write in the node funnels through a single guarded core:
bus-health gate, global rate limit, deadband (cool ≥ heat + 3 °F —
the Honeywell default; +5 would forbid the proven 70/73 pair),
range clamps, cache freshness.
*(2026-11-24; `PHASE5.md` §1–2.)*

**D6. Bus power only through verified isolation.** The node has no
outlet at the wall and must live off the C/D 24 VAC pair — but
only through a converter whose isolation is stated in its
datasheet **and** proven on the bench (input↔output open circuit;
clean 5.0 V out; first bus landing power-only for 10–15 min with
no fault before any data wires). The XWST non-isolated buck is
banned from the bus in any variant. The whole power chain is
connectorised — no soldering in the power path. (Current state,
2026-12-15: the node is still USB-powered; bus power is not in use.)
*(2026-11-24, after the fuse incident.)*

**D7. Panel/emulator platform: ESP32-S3 N16R8.** PSRAM for the
LVGL framebuffer and camera snapshots; the classic ESP32 stays as
the current bus node. Two boards are on hand with assigned roles
(§3). Panel functional decisions are in the timeline (2026-11-17).
*(2026-11-17/18.)*

**D8. The end goal is a full Ion replacement with failover, not a
permanent mirror.** The owner approved the replacement plan on
2026-11-26 (§4). The failover rules are normative
(`EMULATOR-SPEC` §10): **Ion always wins** — on hearing any genuine
0x20 (or boot-persona 0x1F) frame the emulator stops transmitting
immediately; takeover is additionally gated by an explicit enable
switch in Home Assistant, with alerts in both directions; the
takeover threshold must sit **between Ion's recovery time and the
furnace comm-fault timeout** — the two numbers are measured by
tests T-1 (comm-fault timeout) and T-2 (Ion recovery time),
with the window already bounded below (> ~36 s of tolerated
silence, from the reseat capture) and above (~2 min to ODU
standby).
*(2026-11-26.)*

**D9. No firmware ships ahead of power and a clean bus.** Every
build since phase 5 carries the same gate: power decision and
wiring first, 15 minutes of clean bus, then compile, then the
documented first-run checks. Rollback is always the previous
build.
*(Standing rule since 2026-11-24.)*

**D10. No HA profiles or schedule automation for now.** The
owner sets temperatures by hand; the HA package
(`home-assistant.yaml`) is deliberately **not installed**, so
the Day/Evening/Night profiles, hold modes and vacation logic
stay off the table. Consequences, accepted: the HA heartbeat
stays 0, so the dead-man return and the node-offline alert are
unarmed — safe by construction, since the dead-man never fires
before the first heartbeat. Manual setpoints from HA are
unaffected (they are node-side numbers). If only the watchdog
half is ever wanted, the heartbeat automation can be split out
of the package on its own. Next step per the owner's
sequencing: step 4 of §4 (the mode byte), with steps 1–2
measured alongside.
*(2026-11-30.)*

**D11. All automations behind a compile-time feature flag,
default OFF (manual control only).** Trigger: on the first
live evening the Sensor Steering switch was found ON with no
confirmed human action, and the manual cool byte later moved
72 → 83 on its own (the steering pair-builder can produce
exactly 83 = heat cap 80 + 3; the wall's activity re-seed is
the other candidate — the node was unreachable when checked,
so the writer is not proven). The owner's ruling: nothing in
the firmware may move a setpoint by itself; the features stay
in the code but ship disabled. Implementation in
`firmware/thermostat.yaml`: substitutions `automations`
("false") + `automations_internal` ("true") — flip both
together. With the flag off, the four automation switches
(Sensor Steering, Fan Circulation, Fan Control Enable,
Dead-man Return) and their four settings (Room Target, Fan
Minutes Per Hour, HA Heartbeat, Dead-man Hours) are
`internal:` and never reach Home Assistant, and the steering,
fan-circulation and dead-man lambdas all return inert on a
compiled-in `automations_enabled` global. Manual setpoint
writes are unaffected. The features are to be enabled only
when the wall panel UI exists to drive them under
supervision.
*(2026-12-01.)*

**D12. Nursery control kept, renamed, and rebuilt to the
owner's two-state law.** Same night, the owner clarified D11:
the steering feature itself is wanted — what he rejected was
the idiotic name, the visible "second numbers" and a law he
could not predict. Rulings: (1) the switch is renamed
**"Nursery Temperature Control"** and the target number
**"Nursery Target °F"**; both stay visible in HA and are NOT
behind the D11 flag (the flag now covers only fan circulation
and the dead-man return; the steering lambda is gated by its
own switch again). (2) One target only: the pair still exists
inside the wall's 400A row, but the unused byte is parked at
the minimum legal separation and is never a second goal.
(3) The phase-5 feedback/episode law is replaced by the
owner's own on/off law, in his numbers: HEAT — sensor
<= target − 0.7 °F starts a call (wall heat byte = target + 1);
sensor >= target − 0.3 °F stops it (heat byte = target − 4;
the furnace's ~2 min blower tail carries the room the rest of
the way). COOL mirrors (+0.7 / +0.3, bytes target − 1 /
target + 4). Idle pair = target − 4 / target + 4. The pair is
a pure function of (state, target); call state lives in RAM
and adopts equipment-started calls under sensor-side guards
so a just-stopped call cannot re-adopt itself. The
Anticipation % setting is retired with the old law (hidden
behind the flag). Manual setpoint numbers are unchanged and
remain the control whenever the nursery switch is off.
*(2026-12-01.)* Idle-pair addendum (owner, 2026-12-17): the
stop used to park heat at target − 2 (70 at target 72). On the
night of 2026-12-17 the nursery reached its target and the law
went idle, but the gas kept burning: the wall calls heat while
its corridor sensor sits below the heat byte, and the corridor
was below 70. The target − 2 park only ends the call if the
corridor is already at or above it — the blower-tail note
assumed that. The idle pair is now target − 4 / target + 4
(68/76 at target 72), so a stop drops the wall setpoint below
the corridor temperature and the call ends for sure. Pinned by
`tests/test_steering.cpp` (`steer_pair_table`,
`steer_pair_target_rounding`,
`steer_pair_idle_drops_below_corridor`). The adoption boundary
in `steer_next_state` (stored heat > target − 2) is
deliberately unchanged: a stopped call parks at target − 4,
below it, so the blower tail still cannot re-adopt.
Switch-off addendum (owner, 2026-12-10):
turning the nursery switch OFF resets the manual setpoint(s)
from the nursery target, mode-aware — the heat/cool pair gap
is an Auto-mode concept, so Heat mode writes heat = target
only (cool untouched, wherever it sits), Cool mode writes
cool = target only, and Auto/Off/Fan Only (or an unknown or
>120 s stale polled mode) write the pair heat = target,
cool = target + 3. Before this, switch-off wrote nothing and
the house heated to whatever heat byte tracking had last left
standing (target 72, heat at 74 → house heated to 74; the
mirror image over-cools in summer). The reset is one write
through the same guarded write-core the law uses; the
single-side Heat/Cool writes are exempt from the write-core's
deadband guard only (the inert byte may legitimately sit
inside the gap — every other guard still applies). It is
one-shot like the HA setpoint numbers: if a hub guard refuses
(unhealthy bus, stale row cache, rate limit), the pair stays
and the refusal is logged; there is no retry, because after
switch-off the manual numbers are the owner's again. The
decision is `infinitesp_core::steer_off_reset`, pinned by
`tests/test_steering.cpp`. Thresholds addendum (owner,
2026-12-12): the 0.7 / 0.3 hysteresis offsets are now two HA
numbers, "Nursery On Offset °F" and "Nursery Off Offset °F"
(defaults 0.7 / 0.3 — the law above, unchanged until moved),
symmetric and mirrored for heat and cool (heat starts at
target − on, stops at target − off; cool mirrors). The
owner's example: target 72, on 0.8, off 0.2 → the furnace
starts at 71.2 and stops at 71.8. The on offset must stay
strictly above the off offset: a set that would invert the
hysteresis is rejected in the number's set_action with a
warning (the number keeps its old value), and the pure core
falls back to the 0.7 / 0.3 defaults for any insane pair it
is handed (`steer_thresholds_sane` /
`steer_sanitize_thresholds`, pinned by `tests/test_steering.cpp`),
so the furnace can never chatter from a bad offset. The
offsets ride into the 30 s tick through the hub wrappers; the
switch-off reset is untouched. Plausibility addendum (owner,
2026-12-15 — B7, CLOSED): a nursery sensor reading outside
**−10…50 °C is discarded as invalid** (bounds inclusive:
−10 and 50 accepted, −10.1 / 50.1 rejected). On discard the
law stays silent exactly as if there were no temperature at
all — no pair writes, same as a stale or NaN reading. The
900 s staleness gate is unchanged. The gate is the pure-core
validation `infinitesp_core::steer_sensor_reason` (reason
enum: ok / off / NaN / clock unsynced / stale / out of range,
precedence NaN > clock > stale > range), applied by the
30 s tick before `steer_next_state` is ever called; the tick
records the reason in the `steer_sensor_reason` global and
logs `sensor invalid (… reason=BLE out of range) - no
steering`, so the discard is visible to the R1
steering-status text sensor instead of silence. Pinned by
`tests/test_steering2.cpp` (`steer_b7_*`). RMW base-row
validation addendum (2026-12-15 — R4, registry C19): before any
full-row read-modify-write (400A comfort rows, 4605 SYSCTRL)
the cached base row is validated, because the row IS the write
— a corrupt base would go back to the wall whole. The row must
be exactly 35 bytes, hold no embedded valid frame (a glued
frame, upstream infinitesp #48), and keep every structured byte
in range: comfort setpoints 40–99 °F (9–74 half-degrees °C on a
Celsius bus), fan 0–3, SYSCTRL mode byte 0–4. A row that fails
is refused with a log line, never repaired; the next poll
refreshes the cache. The validator is the pure core
(`infinitesp_core::comfort_row_valid_for_rmw` /
`sysctrl_row_valid_for_rmw`), pinned by
`tests/test_rmw_validation.cpp`. Node version (owner, 2026-12-12):
the node firmware build is a single constant
(`infinitesp_core::kNodeFwVersion`, bumped per node PR, now 46),
exposed in HA as a diagnostic text sensor "Node Firmware
Version" and printed in the boot log (`firmware node-fw build
31`), so the build the live node runs is visible in HA.

---

## 3. Current state — end of 2026-11-30

- **The unified build (phase 5/6) is in service.** The owner
  flashed the unified firmware over OTA, walked the Ion through its equipment re-confirmation
  pass, and the build validated the same day: clean bus (zero
  CRC errors at first check), all ten setpoint numbers live in
  HA with the manual pair at the wall's own values, both BLE
  room sensors reporting (after a kit defect was fixed — the
  first kit carried the repository's masked sensor MACs), and
  the console OAT answer corrected to the ODU source. The Ion
  remains the master (D1); the wall currently stands at Off by
  the owner's hand.
- **The HA package is not installed** (D10): no profiles, no
  heartbeat, dead-man unarmed. Manual control only, by the
  owner's choice.
- **Access changed on 2026-11-30:** the assistant now has a
  Tailscale route into the home LAN (the owner's PC advertises
  the subnet), so node console, ESPHome API state and bus
  captures are checked assistant-side directly. ESPHome
  compilation still happens only on the owner's Windows PC.
- **Bus power: not in use** (corrected 2026-12-15 — the "landed"
  claim in this snapshot was wrong; the node is USB-powered. The
  two candidate options were a component chain around an isolated
  Mornsun URB4805 and the ready-made PowerStream PST-ACDC2405-15 —
  neither is fitted).
- **Both ESP32-S3 boards have arrived.** Assigned roles:
  board №1 — mirror / shadow emulator: **RX-only** on the bus (no
  transmitter connected), runs the control law in parallel on the
  nursery BLE sensor's temperature (the bus provably carries no
  room-temperature channel) and logs divergences against the real
  Ion's bursts. Board №2 — the gradual assembly: sensors, then
  the panel / full thermostat.
  The shadow firmware itself is not yet written; its specification
  is `EMULATOR-SPEC` plus the divergence-logging requirement.
- **Knowledge base is complete and published** (§1, Publication):
  protocol map, emulator spec, firmware analysis, verification
  corpus, evidence exhibits. Offline, only *data* remains open —
  §5 below — not code.
- **Open small items:** the mode byte is still unidentified (no
  remote On/Off). Mode-experiment session 1 was held 2026-11-30:
  no single mode byte in the set the control serves to reads,
  the 3B02 candidate is closed, and a cooling-armed pattern in
  table 490A is the live lead
  (`docs/evidence/mode-experiment-2026-11-30.md`); the
  console's MODE answer reads the node's own SAM image, not the
  wall (the Ion never reports its mode to the SAM), and is to be
  made to answer UNKNOWN in a later build instead of a stale
  value; byte 30 (fan) writes are untested live; four orphaned
  TEST entities from the phase-3 era remain to be deleted in
  Home Assistant.

---

## 4. The 10-step plan to replace the Ion

Approved 2026-11-26. Steps 1–4 are measurements and captures;
5–7 build the emulator in shadow; 8–10 take it live. The failover
design constraints of D8 apply to every step from 6 on. The owner's
sequencing across tracks: **power and a real bus on/off (the mode
byte) first, then voice, then the panel**.

| # | Step | Criterion / what it produces |
|---|---|---|
| 1 | **Measure the furnace comm-fault timeout**: Ion off the bus under capture, at idle and mid-call; also watch the ODU at its ~2 min standby mark (test T-1). | The exact timeout. Lower bound already known: > ~36 s with no equipment reaction. This number and step 2's bound the takeover threshold. |
| 2 | **Measure Ion's recovery time** after a power cycle (test T-2 covers the boot variants). | Boot-to-first-frame and boot-to-steady numbers for the threshold's other bound. |
| 3 | **Seasonal captures** of Ion's commands and the equipment's reactions: deep-winter gas heat / defrost now; summer cooling, part-load and changeover transients in season (test T-5). | Closes B-5; validates the CFM anchors at the extremes. |
| 4 | **Mode-experiment session 1** (test T-4): register diffs across Heat / Cool / Auto / Off at the wall; SYSCTRL byte 49 and 3B02[22] in all four states; a fan-only setting separates the mode word's R = 3 vs R = 4. | The mode byte identified → remote On/Off becomes possible; kit is built and waiting. |
| 5 | **Emulator specification** from the captures and the firmware analysis. | **Done** — `EMULATOR-SPEC` (frame layer, boot script, served tables, control law, failover constraints), corrected by the 2026-11-26 verification fleet. |
| 6 | **Shadow emulator** on S3 board №1: RX-only, computes the law in parallel, logs every divergence from the real Ion's bursts. | Weeks of running with **zero unexplained divergences**; simultaneously the calibration route for B-12 and the behavioural pinning of B-2. |
| 7 | **Its own room-temperature sensor** in the living zone as the control loop's input (board №2 track; the nursery BLE sensor serves the shadow phase). | A temperature channel the emulator owns — the bus has none. |
| 8 | **Control loop + failover watchdog**: continuous presence check on 0x20 frames (Ion is the bus's only initiator); takeover after the measured silence threshold; instant yield on any genuine 0x20/0x1F frame; HA enable switch and two-way alerts. | The D8 rules implemented and bench-proven against recorded captures before any live bus test. |
| 9 | **First live driving**: Ion physically off the bus, short attended sessions, emulator runs the house. | Sessions complete with the equipment behaving per spec; rollback is mechanical — put the Ion back. |
| 10 | **Combat failover for the winter season**: emulator resident as the hot spare (and eventual replacement), Ion retired or kept as the fallback. | A full heating season under failover coverage. |

---

## 5. Open questions — the remaining gaps are data, not code

From `EMULATOR-SPEC` §11 (verification state 2026-11-26). The
control law's code is fully recovered; what is missing is four
items of installation data, each with a named closing route:

- **B-2 — the equipment class word (CC52).** Primary candidates
  {0x8141, 0x91C1} are formula-identical, so coding proceeds on
  them; {0x8142, 0x91C2, 0xC195} are not excluded. *Closed by:*
  behavioural pinning during the shadow phase (step 6), or a
  runtime snapshot — for which no read channel is known.
- **B-5 — cool part-load behaviour.** The single captured cooling
  call ran at capacity 5.0 from its first burst to its end;
  whether `0605` ever takes values 1.0–4.0 in real weather, and
  the producer law if it does, is unknown. The v1 law ships with
  the proven "5.0 for the whole call" behaviour. *Closed by:*
  a long mild-weather cooling capture (step 3 / T-5).
- **B-11 — the heat staging producer** was not isolated in the
  firmware image (five candidate functions). Low rank: the
  hysteresis form is proven on the cooling machine, and the
  captured heat staircase suffices to implement against.
  *Closed by:* static isolation of one candidate, or a heat-call
  capture with demand logged against stage flips.
- **B-12 — the control law's configuration values** (gain and
  table parameters: G, the CA04/CA24/C880/CD1C set, the
  personality byte, store[8], the CFM table contents, selectors).
  The values live at known addresses but there is no channel to
  read the unit's RAM. *Closed by:* shadow-emulator calibration
  (step 6) — feed the emulator the same inputs as the Ion and fit
  the parameters until its outputs track the real bursts — or
  behavioural pinning per parameter.

Blocking live tests, for completeness: T-1 (comm-fault timeout,
= step 1), T-2 (boot variants, = step 2), T-3 (equipment exception
behaviour — the only test that transmits probes; requires an
explicit go-ahead), T-4 (mode experiment, = step 4), T-5 (seasonal
captures, = step 3).

---

*Sources: `docs/THERMOSTAT-PROTOCOL-MAP.md`,
`docs/EMULATOR-SPEC.md`, `SAM-REGISTRATION-RESEARCH`,
`DIRECT-WRITE-RESEARCH`, `400A-TEST-RESULT`, `PHASE3-CONTROL.md`,
`PHASE4-SENSOR.md`, `PHASE5.md`, `PHASE6.md`, the firmware-analysis
stages and audits, and the project log through 2026-11-26.*
