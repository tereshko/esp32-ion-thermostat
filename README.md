# DIY Thermostat for the Carrier/ICP "Ion" Bus

Reverse engineering of the RS-485 communication bus used by Carrier / ICP
**Ion System Control** (SYST0101CW) communicating thermostats, and an
ESPHome-based path to first *mirror*, then *back up*, and eventually
*replace* the wall control — without ever leaving the furnace and outdoor
unit without their own board-level protections.

Test installation: Heil G80CTL two-stage gas furnace (107K BTU/h) +
Heil HVA9 variable-speed outdoor unit (5 ton) + EN(A,D)4X61 evaporator
coil, one zone, thermostat firmware v4.79.

> **Safety first.** All compressor and ignition protections (anti-short-cycle,
> pressure-switch lockouts, purge/proving timings) live in the furnace and
> ODU control boards, not in the thermostat — verified against the factory
> service manuals. The thermostat layer only computes setpoints and demand.
> Nothing in this repository has ever driven the equipment without the stock
> wall control present and able to take over. Proceed at your own risk; if
> you are not comfortable around 24 VAC control wiring and RS-485, do not
> replicate this.

## Start here

**[`docs/HOW-IT-WORKS.md`](docs/HOW-IT-WORKS.md)** — the distilled guide:
the wire protocol, the poll/burst schedule, boot and commissioning, the
tables that matter (including the writable 400A comfort table), why SAM
registration is a dead end and how 400A control works anyway, the recovered
control law (demand, staging, CFM), where the protections live, the
failover design, hardware/wiring/power, and what is still unknown.
The full wiki behind it — evidence, derivations, verification — is mapped
below.

## Status (2026-12-07)

- **Protocol: fully mapped and independently re-verified** — frame layer,
  schedule, boot, served tables and the complete control law were extracted
  from the thermostat firmware image and re-derived from primary artifacts
  in a 20-way independent verification pass.
- **Node: live on the bus since 2026-11-30.** The unified firmware
  (`firmware/thermostat.yaml`) is flashed and validated: guarded 400A
  setpoint writes, nursery steering from a BLE room sensor, and full bus
  telemetry in Home Assistant. The node is powered over USB; bus power
  is not in use (owner, 2026-12-15 — an earlier claim of bus power
  from 2026-11-30 was wrong).
- **HVAC mode control proven 2026-12-01:** the system mode (Auto / Heat /
  Cool / Off) is written through table 4605 and switched live from Home
  Assistant.
- **Wall panel (`panel-fw/`): in bench testing.** ESP32-S3 + LVGL UI
  running on local state and the panel's own sensors (no bus link yet);
  display output runs on the esp_lcd SPI DMA path. Since build 28
  (2026-12-11) the SPI clock is 26.7 MHz with the serialized flush
  and a 30 s idle self-healing redraw: a garbled band at the old
  diagnostic 40 MHz proved the corruption electrical (Dupont bench
  wiring), not a flush race — see
  `docs/PANEL-HARDWARE-AND-DESIGN.md` §9.2. The build uses -Os.
- **Not built yet:** the failover/shadow takeover (designed in the wiki)
  and the panel's bus link. Open decisions and review findings are
  tracked in [`TODO-REVIEW-2026-12-05.md`](TODO-REVIEW-2026-12-05.md)
  and [`TODO-REVIEW-2026-12-07.md`](TODO-REVIEW-2026-12-07.md).

## The knowledge base (wiki)

Everything the project has established, organised so a new reader — human
or AI — can go from zero to full context without asking anything:

**Reading order**

1. **[`docs/HOW-IT-WORKS.md`](docs/HOW-IT-WORKS.md)** — the distilled
   guide: how the bus, the control law and this node work, in one file.
2. **[`docs/THERMOSTAT-PROTOCOL-MAP.md`](docs/THERMOSTAT-PROTOCOL-MAP.md)**
   — the wire truth in full detail: steady state, served tables, cold
   start, cadence limits, scenario deltas, the gap list, errata and the
   2026-11-26 verification corrections.
3. **[`docs/EMULATOR-SPEC.md`](docs/EMULATOR-SPEC.md)** — the
   implementation-ready specification of a replacement thermostat:
   frame layer, boot, served tables, control law, protections,
   failover constraints, open gaps.
4. **[`docs/evidence/`](docs/evidence/)** — proof from the capture
   logs: the corpus inventory and session index, and exhibits computed
   from ≈84 000 frames — boot milestones, burst anatomy, the all-zero
   SAM mirror by count, the honoured 400A writes, heating/cooling
   calls, and the 36 s thermostat-silence capture.
5. **[`docs/firmware-analysis/`](docs/firmware-analysis/)** — how each
   fact was derived from the firmware image: the stage reports
   (B–Y, AA, Series C, versions, the 060B byte), two independent
   audits, SAM registration research, the direct-write research and
   the live 400A test report.
6. **[`docs/verification/`](docs/verification/)** — the 20-report
   independent re-derivation of every load-bearing claim from the raw
   artifacts, CONFIRMED / REFUTED per claim.
7. **[`docs/research/`](docs/research/)** — external sources: the
   SAM01-01XA ASCII spec analysis, infinitive register layouts, the
   gofinity boot-capture cross-check, Clarinox stack notes, sweeps,
   the open upstream thread (nebulous/infinitesp#61), the
   26-function thermostat-algorithms research phase 6 was built
   from, the ecobee design-token research, the ST7796 readability
   report, and the HaloWatch motion notes.
8. **[`docs/firmware-history/`](docs/firmware-history/)** — the
   build-by-build write-ups of the node firmware (what each iteration
   changed and why), the mode-experiment plan and the bench-test
   notes. The code itself is unified — see `firmware/`.
9. **[`docs/WRITE-4605-SEMANTICS.md`](docs/WRITE-4605-SEMANTICS.md)**
   — what a write to the system-mode table 4605 actually does in the
   thermostat's firmware: the full 22-member field map, the
   zero-fill semantics for short frames, and why the mode write is
   only ever a full read-modify-write.

**Project state, hardware, panel**

- **[`docs/STATUS-AND-PLAN.md`](docs/STATUS-AND-PLAN.md)** — where the
  project actually stands, the decision log, and the 10-step plan to
  replace the stock control.
- **[`docs/BACKGROUND-HVAC.md`](docs/BACKGROUND-HVAC.md)** — why the
  project exists: the dead W/W1 furnace input and the one-stage W2
  fallback, why 24 V cooling is impossible, the stock control's dead
  Wi-Fi, and the spare-control plan if it dies first.
- **[`docs/HARDWARE-AND-POWER.md`](docs/HARDWARE-AND-POWER.md)** — the
  full parts inventory and the power-supply design space, including
  the isolation rule learned from the 2026-11-24 incident.
- **[`docs/PANEL.md`](docs/PANEL.md)** — the wall-panel build (ESP32-S3
  + display): hardware, UI specification, owner decisions. (Currently
  in Russian; it is the 2026-11-17 design spec — the as-built record
  is the next entry.)
- **[`docs/PANEL-HARDWARE-AND-DESIGN.md`](docs/PANEL-HARDWARE-AND-DESIGN.md)**
  — the panel as it actually is: the bench board and its real flash,
  the as-built pin map, parts measurements, PCB v1 defects and v2
  state, the readability research, the UI decisions, and the
  SPI/display-corruption investigation.
- **[`docs/HISTORY.md`](docs/HISTORY.md)** — milestones and PR #2–#17,
  one line each, with the bench verdicts.
- **[`docs/OPEN-ITEMS.md`](docs/OPEN-ITEMS.md)** — every open item in
  one index, grouped by what blocks it (owner decision, bench time,
  queued work).
- **[`docs/ENTITY-INDEX.md`](docs/ENTITY-INDEX.md)** — the file-level
  index: core config, entity ids, helper/automation logic, what the
  node serves as a SAM, the console surface.
- **[`docs/HOME-ASSISTANT.md`](docs/HOME-ASSISTANT.md)** — the HA side:
  the node in Home Assistant, the full entity inventory, the Mushroom
  dashboard (`home-assistant/ha-dashboard-mushroom.yaml`), and the
  live-vs-repo entity ID mismatch.

## Repository layout

- `docs/` — the knowledge base above.
- `firmware/` — the unified ESPHome node firmware (`thermostat.yaml`),
  its components, the Home Assistant package (`home-assistant.yaml`),
  and build/operating notes (`firmware/README.md`). Copy
  `firmware/secrets.yaml.example` to `secrets.yaml` and fill in your own
  values; sensor MAC addresses in the configs are placeholders.
- `home-assistant/` — the Mushroom dashboard
  (`ha-dashboard-mushroom.yaml`); the HA side is documented in
  `docs/HOME-ASSISTANT.md`.
- `tools/capture.py` — the bus capture client used to record the JSONL
  traces the analysis is derived from.

## Working rules

- **Branch → PR → merge. Never push to `main` directly** — the
  owner wants to see what work is happening, and the PR is where it
  shows. Commits are authored by the repository owner only.
- **Tests are the spec** (`TESTING.md`): the host suite pins the bus
  protocol core and the control laws to golden vectors from real
  captures. Tests may be **added**, never modified or deleted
  without the owner's explicit approval — a failing test means the
  code is wrong. Run the suite before every firmware commit and
  report the result.
- **Toolchain parity:** node firmware builds with **ESPHome
  2026.10.0**; panel firmware with the pinned PlatformIO/LVGL set
  in `panel-fw/platformio.ini`. A build produced by a different
  toolchain is not the build that was verified.
- **Panel firmware version = PR number:** `PANEL_FW_BUILD` in
  `panel-fw/include/version.h` is the single source of truth for
  the boot banner and About screen. Every panel-fw PR bumps it to
  that PR's own number in the same commit; docs-only PRs do not
  touch it. (The bench panel ran PR #21 as build 21; the heap fix
  ships as build 24.)
- **Panel build hand-over:** a panel build ships as a zip of
  exactly 34 entries — `panel-fw/platformio.ini`, `panel-fw/src/`,
  `panel-fw/include/` under the `panel-fw/` prefix, no build
  artifacts, no `secrets.h`. Before a zip is handed over, it is
  **unpacked into a clean directory and built from the unpack**;
  a tree that only builds in place proves nothing. The frames from
  that build are then eye-verified (see `panel-fw/README.md`,
  host-render harness).

## Hardware (current node)

- ESP32 (DevKit, CP2102) on a perfboard carrier, MAX13487E RS-485 module.
- Bus: 38400 8N1; wall cable DX+ green, DX− blue, C white, D red (24 VAC).
- LYWSD03MMC BLE room sensors (ATC firmware, ATC1441 advertising).
- Target platform for the mirror/panel builds: ESP32-S3 (N16R8).

⚠️ **Power warning, learned the hard way:** never power the node from the
C/D pair through a non-isolated buck converter — the C wire is the bus
common, and a non-isolated converter shorts C to D through its bridge.
Use a converter with datasheet-rated isolation and bench-verify
(input↔output open circuit, clean 5.0 V out) before connecting anything
to the bus. Details in the guide, §10.

## Development workflow

One firmware, one knowledge base. Every validated build lands here as its
own commit with the matching notes, so the history doubles as the lab
notebook.

## Credits and license

This project builds on — and would not exist without:

- [InfinitESP](https://github.com/nebulous/infinitesp) by nebulous
  (MIT) — the ESPHome SAM implementation the node firmware derives from;
  a vendored copy with its license lives under `firmware/components/`.
- [infinitive](https://github.com/lurgh/infinitive) by Andrew Danforth
  (MIT) — SAM register layouts that cross-checked byte-for-byte.
- [gofinity](https://github.com/bvarner/gofinity) by Bryan Varner (MIT) —
  the 2014 Bryant Evolution boot capture used as an independent corpus.

Every load-bearing claim is tied to a primary artifact and was
independently re-verified.

Repository content is released under the MIT License (see `LICENSE`
and `NOTICE`). Vendor firmware images, vendor manuals and raw bus
captures are **not** included in this repository.
