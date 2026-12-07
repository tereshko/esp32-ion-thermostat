# Host-platform scenario tests (unit tests, stage 2)

Stage 1 (`tests/` one level up) pins the pure protocol core.
This stage runs the **whole production component** — the same
`infinitesp.cpp` the wall node runs, compiled unmodified — and
drives it end to end against a fake wall.

## How it works

- `infinitesp-host-test.yaml` builds the component for ESPHome's
  `host` platform. ESPHome 2026.10 ships a real host UART
  (`HostUartComponent`, termios), so the component talks to a
  PTY exactly as it would to the RS-485 UART — no stub headers,
  no component changes.
- `run_host_tests.py` creates the PTY, points the symlink the
  YAML names (`/tmp/infinitesp-uart-pty`) at it, launches the
  compiled `program`, and plays the wall: it answers the
  component's polls with rows from real captures (4605 from
  `traces/4605-test-2026-12-01`, 400A from the 2026-10-30
  capture; the 3B02/3B03 seat replies as captured) and adopts
  written rows the way the real wall does.
- The mode change is triggered through a template select that
  mirrors `thermostat.yaml`'s "HVAC Mode" select (same options,
  same `set_action` body). A 500 ms interval in the test YAML
  polls a trigger file and performs the select call — the same
  path a Home Assistant select call takes. That file trigger
  (plus `host_test_shim.h`) is the only test seam, and it lives
  in the test YAML, not in the component.

## Scenario: 4605 mode write, end to end

1. The component's dedicated SYSCTRL poll reads 4605; the wall
   serves the golden row (byte 8 = 3, off) and the component
   caches it.
2. The driver triggers "Heat". The component must emit a write
   frame **byte-identical** to the golden frame: func 0x0C,
   0x92 → 0x20, payload `{00 46 05}` + the full 35-byte row with
   only byte 8 changed (3 → 1), valid CRC. Retransmits repeat
   the same bytes and are checked too.
3. The wall adopts the row; the next 4605 reply serves byte 8
   = 1 and the component must log `4605 mode write verified`
   (and never `VERIFY MISMATCH`, never a guard refusal).
4. Contract check for the whole run: no write frame to any
   thermostat register other than 4605.

## Spike findings (ESPHome host platform, 2026.10.0)

What it took to stand the component up on host — **zero
production changes**:

- The `uart` `port:` validator requires a path of the form
  `/X/Y` that exists at config time, so the PTY symlink must
  exist before `esphome compile`, not just before the run.
  The driver creates it before building.
- `infinitesp.cpp` includes the `time` component's headers;
  the node YAML gets them from its HA/SNTP platforms. The
  test YAML adds the host platform's own `time: - platform:
  host` — that was the only config shim needed.
- Everything else (auto-spawned entities, preferences, the
  SAM emulation, poll cadences) compiled and ran as-is.
  `millis()` on host is wall-clock, so the scenario is
  real-time: the first SYSCTRL poll lands at ~45 s and the
  verification at the next one. A full run takes ~1 minute.

## Run

```sh
bash tests/host/run.sh
```

Needs the ESPHome venv used for the node builds
(`~/workspace/.venv-esphome`) and a host C++ toolchain for the
first build. Exit code 0 = PASS.
