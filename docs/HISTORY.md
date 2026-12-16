# Project history — milestones and pull requests

One line per event: what changed, and the bench verdict where one
exists. Detail lives in the linked documents; this file is the index
of *when* things happened and *how the bench judged them*. The
pre-repository firmware phases (October–November 2026) are recorded
in `firmware-history/`; the decision log is `STATUS-AND-PLAN.md`.

## Before the repository (Oct–Nov 2026)

- 2026-09-24 — HVAC diagnosis: cooling is bus-only (the ecobee cannot
  drive it), the Ion is the system brain, its Wi-Fi module is dead.
  `BACKGROUND-HVAC.md`.
- 2026-10-28 — the bus-jam incident: node wires landed in the wrong
  (black G) terminal row held RXD low and the Ion lost the furnace.
  Root cause and the bench rule are in `HARDWARE-AND-POWER.md`.
- 2026-10-29/30 — phases 1–2: bus capture works; the SAM registration
  path is proven a dead end (the Ion never registers a SAM);
  control via table 400A established as the contract.
  `firmware-history/PHASE1-2.md`.
- 2026-11-03 — phase 3 control build flashed and validated with a
  live call; phases 4–6 follow (sensor steering, fan circulation,
  profiles/holds, dead-man). `firmware-history/`.
- 2026-11-24 — the XWST power incident: a non-isolated buck shorted
  bus C/D and blew the furnace fuse. The module is banned;
  `HARDWARE-AND-POWER.md`.
- 2026-11-26 — this repository created (public). The unified node
  firmware becomes the single codebase.
- 2026-11-30 — the unified build is live: 10 setpoints in HA, OAT
  from the outdoor unit, both room sensors steering. The node is
  powered over USB; bus power is not in use (corrected 2026-12-15 —
  the earlier "bus power (Mornsun chain)" claim was wrong; whether
  the chain was ever fitted is unrecorded).

## December 2026 — the node

- 2026-12-01 — **system mode proven**: writing table 4605 changes the
  mode on the wall; all four values (Auto/Heat/Cool/Off) verified
  against wall photos. The mode byte had been "unidentified" until
  the firmware image was read. `WRITE-4605-SEMANTICS.md`,
  `../TESTING.md`.
- 2026-12-01 16:44 — the node crashes on the `rx_hex_log_` RX hex
  dump in `loop()`. Fixed in `88c4068` (the dump is removed).
- 2026-12-01 — the unexplained cool-setpoint jump 72→83 °F: writer
  never proven; recorded as decision D11 in `STATUS-AND-PLAN.md`.
- 2026-12-07 — the fan-ownership bug (found by external review) is
  fixed in `b0cedd2`: `circ_step()` is the single fan writer,
  circulation state is restored across reboots, +12 core tests.
  **The node has not been reflashed since** — both December fixes
  are in the tree, not yet on the wall.
- 2026-12-10 — **PR #23** (merge `6411e60`): mode-aware setpoint
  reset when nursery control is switched off (Heat: heat = target
  only; Cool: cool = target only; otherwise target / target + 3),
  one-shot, no retry. The owner's catch: after switch-off the
  house had heated to the last tracking heat byte (74 at target
  72). **Not flashed yet.**
- 2026-12-12 — **PR #29** (merge `300b4ba`): the nursery
  hysteresis offsets become two HA numbers — On Offset 0.1–1.5
  (default 0.7), Off Offset 0.1–1.0 (default 0.3), symmetric and
  mirrored for cool; a set that would invert the hysteresis is
  rejected. Tests 70/834/0. **Not flashed yet.**
- 2026-12-12 — **PR #30** (merge `e7a2f2e`, docs only):
  `docs/HOME-ASSISTANT.md` + the Mushroom dashboard in the repo.
  Found: live HA control entities use `korridor_diy_thermostat_*`
  vs the repo-predicted `diy_thermostat_*`; the live nursery
  target is `..._nursery_target_degf` vs slugified
  `..._nursery_target_f`.
- 2026-12-12 — **PR #31** (merge `7e29e80`): node firmware
  version in HA — `kNodeFwVersion = 31`, text sensor
  "node-fw build 31", bumped per node PR like `PANEL_FW_BUILD`;
  host scenario: the fake wall adopts 400A rows and the steering
  write verifies byte-identical. Tests 71/836/0. **Not flashed
  yet — the owner plans the OTA flash the next day.**
- 2026-12-12 03:47 — **no-heat incident (open diagnostic):**
  nursery 71.6 °F, target 73 °F, Heat, control ON, pair stuck at
  70/74; the furnace did not start. Code audit: no bug provable;
  70/74 is the idle pair for target 72, so the law had not
  written since the target moved. Suspects: BLE data older than
  900 s, a hub-guard write refusal, old firmware on the node.
  Detail: `OPEN-ITEMS.md`, `STATUS-AND-PLAN.md` addendum
  2026-12-10 → 2026-12-12.
- 2026-12-15 — **PR #46 (combined node release):** F1–F5 core
  fixes, B7 nursery-sensor bounds (−10…50 °C, node part only),
  R1 steering-status sensor + per-exit logs + boot line, R2
  readback-only repeats, R3 dead-man vs steering exclusion, R4
  glued-frame RMW validation, R6 `bus_jsonl.uart_id` config
  guard, R7 log ring buffer + "Dump Log" button, R8 PTY/replay
  shell tests. `kNodeFwVersion` 35 → 46, bumped once for the
  whole bundle. Unit suite 327 tests / 35,374 checks / 0
  failed; host scenario 31/31; R8 driver 29/29; ESPHome
  2026.10.0 compile PASS (RAM 86.1%). The two F1 test
  replacements (short/overlong rows refused) are spec changes
  approved by the owner. **Not flashed yet — one OTA flash by
  the owner after the merge; C1 closes only on a confirmed
  live heat call after it.**
- 2026-12-15 — **PR #47 (halve R7 log ring buffer):** capacity
  200 → 100 lines (100 × 120 bytes, worst case 12,008 bytes ≈
  11.7 KiB) on the owner's word, after RAM hit 86.1% at PR #46.
  Line width, wrap-around, Dump Log button and steering-status
  behavior unchanged. `kNodeFwVersion` 46 → 47. Unit suite 327
  tests / 35,374 checks / 0 failed; ESPHome 2026.10.0 compile
  PASS (RAM 76.5%, Flash 73.0%). **Not flashed yet — one OTA
  flash by the owner; this PR does not change any behavior
  except the ring capacity.**
- 2026-12-16 — **PR #50 (verify-record fixes):** four problems
  in write confirmation and failure handling, found by an
  external review of build 47 and confirmed against the code.
  (1) A reply could verify a write still queued — the drain now
  marks the armed verification sent only when the frame leaves,
  the reply handler judges only sent writes, and a dropped write
  disarms its verification. (2) The R2 repeat bypassed the write
  guards — the repeat row must now pass R4 validation and the
  3 °F deadband (`verify_repeat_row_ok`); a failing repeat is
  refused and the verification disarmed. (3) Circulation could
  hang on the shared verify record — the tick settles on the
  served row too (row refreshed by a real reply after parking)
  and a 120 s park timeout clears and re-decides. (4) Dead-man
  could count a stale 68/78 confirmation — the handled check now
  requires the current cached pair to agree, and the in-flight
  check runs first. `kNodeFwVersion` 47 → 48. Unit suite 339
  tests / 35,386 checks / 0 failed (12 new in
  `tests/test_verify_fixes.cpp`); host scenario 39 checks passed
  (new scenario 5: bus flood — 2,563 flood frames — queued write,
  drop disarm, no resurrection; first run flaked once on flood
  scheduling jitter, cadence tightened 20→15 ms, then green 3×);
  ESPHome 2026.10.0 compile PASS (RAM 76.5%, Flash 73.1%). **Not flashed yet — one OTA
  flash by the owner after the merge; C1 still closes only on a
  confirmed live heat call after a flash.**

> Note: PR #18–#28 (2026-12-06 → 2026-12-11: the knowledge-base
> PR, Wi-Fi provisioning, panel builds 24–28) are not yet indexed
> in this file — see `git log` and `PANEL-HARDWARE-AND-DESIGN.md`
> until they are.

## December 2026 — the panel, PR by PR

The panel firmware (`panel-fw/`) is developed in batches: fixes
accumulate and ship only on the owner's word, and every build is
verified by eye on rendered frames before it is handed over (the
rules are in `../panel-fw/README.md`).

- **PR #2** — SPI 80 MHz research merged
  (`RESEARCH-SPI-80MHZ-2026-12-07.md`): the overclock analysis and
  the mitigation ladder.
- **PR #3** — Build 1 (ladder step 1: full GPIO drive strength +
  CS delays). **Bench verdict: black screen.**
- **PR #4** — Build 1a: bisection — both knobs reverted
  (CAP_3 and `cs_ena_pretrans`). **Bench verdict: picture back at
  80 MHz.** Both knobs stay off permanently.
- **PR #5** — Build 2: the UI batch plus the async (esp_lcd DMA)
  flush design.
- **PR #6** — the header microphone centred by ink between the
  weather icon and the hamburger (it had shipped off-centre twice
  by arithmetic centring).
- **PR #7** — the remaining UI-package tails closed.
- **PR #8** — the QDtech vendor init block, bpp 8 display fonts, the
  RGB565-snapped palette. **Bench verdict: "much better"** — the
  readability step-change; research in
  `research/READABILITY-RESEARCH-2026-12-08.md`.
- **PR #9** — scrolling-text (marquee) labels (`b4780d0`) + the fan
  segment pixel fix. The marquee later turned out to be the traffic
  source that made wiring glitches constantly visible
  (`PANEL-HARDWARE-AND-DESIGN.md` §9.2) and was removed by design in
  PR #16.
- **PR #10** — three bench bugs fixed + the bulk of the 2026-12-08
  external review applied (12 text fonts regenerated at bpp 8 with
  gamma pre-correction). **Bench verdict: artifacts + one black
  screen** — opened the §9.2 investigation.
- **PR #11** — CI for panel-fw.
- **PR #12** — README corrections.
- **PR #13** — the −Os diagnostic: −O2 exonerated; the real find was
  the −O0 trap (`build_unflags` + `build_flags` silently stripping
  optimisation; a 1,689,008-byte firmware).
- **PR #14** — the 40 MHz SPI diagnostic clock. Bench verdict still
  owed.
- **PR #15** — README updated to state the diagnostic configuration
  (40 MHz, −Os) as the current truth.
- **PR #16** — rows restacked to the two-line ecobee pattern at
  22/20 px, active-profile indication, centred Adjust screen, the
  Voice volume slider (the single sanctioned slider). The marquee
  eliminated by design in this batch.
- **PR #17** — fonts 22/18, toggle rows single-line, the derived
  Comfort↔System-Mode coupling
  (`PANEL-HARDWARE-AND-DESIGN.md` §8), centred profile editor,
  steppers moved closer to the digits.

## Small fixes worth remembering

- The fan-segment pixel (PR #9): a single misplaced segment in the
  fan icon — the class of bug only a rendered frame catches.
- Picker overlay guards and the Cancel-path cleanup landed with the
  review batches (PR #10, TODO B1/B6).
- ~~The About screen says "panel-fw 1.0" while the boot banner says
  "build 1.2"~~ — **closed with build 24 (2026-12-10):** one
  constant, `PANEL_FW_BUILD` in `panel-fw/include/version.h`,
  drives both the boot banner and About; the build number is the
  number of the PR that produced it.
