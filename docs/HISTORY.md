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
  from the outdoor unit, both room sensors steering. The node runs
  on bus power (Mornsun chain) from this date.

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
- **Still open:** the About screen says "panel-fw 1.0" while the
  boot banner says "build 1.2" — a cosmetic version mismatch,
  recorded in `../TODO-REVIEW-2026-12-07.md` and `OPEN-ITEMS.md`.
