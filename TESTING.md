# Testing policy

This project is pinned by unit tests. The tests are the executable
specification of the bus protocol and the control laws; the firmware code
rests on them, not the other way around.

## Layout

- `tests/` — host-side test suite (plain C++, no ESP32 required).
- Golden vectors are real frames and table rows captured from the live bus
  (`traces/` in the development workspace). They are data, not opinions.

## Rules

1. **Tests are append-only for agents.** An agent working in this repository
   may ADD tests. It must never modify, weaken, or delete an existing test
   without the repository owner's explicit approval. Changing a test means
   changing the specification.
2. **A failing test means the code is wrong** until the owner says
   otherwise. Do not "fix" a red test by editing the test.
3. **Run the suite before every firmware commit** and report the result.
   A commit that changes protocol or control-law code without a green
   suite is not done.
4. **New protocol knowledge becomes a test first**: when a bus behavior is
   proven on the live system (a new table, an encoding, a guard), the
   behavior is added to the suite as a golden-vector test in the same
   change that documents it.
5. Refactors of tested code must be behavior-identical: the same suite,
   unmodified, stays green before and after.

## What the suite covers

- Frame codec and CRC against real captured frames.
- Table 400A activity-row layout (manual slot offsets, fan encoding).
- Table 4605 mode encoding (0 auto / 1 heat / 2 cool / 3 off / 4 fan only)
  and its mapping to the emulator `set_mode` encoding (3 and 4 swapped).
- Nursery steering law (D12): setpoint pair as a pure function of state and
  target, start/stop thresholds.
- Cache freshness semantics: a write never refreshes a row's timestamp.
- Write guards: deadband, rate limit, bus-health gate.
- Fan circulation ownership: ownership is claimed only on an
  accepted LOW write and dropped only on an accepted AUTO
  restore (or when the byte no longer holds our Low) — a
  refused restore keeps ownership and retries next tick.
- Furnace operating state: the 0316 heat-stage decode (0/1/2)
  and the 0306 burner word (02 A8 = burning) gated on the
  steady-state 0305 marker — including the commissioning
  transient, where the same 02 A8 word must read as OFF.
- CI compile gate (`.github/workflows/esphome-compile.yml`): the
  node firmware must compile on every push, dummy secrets.
- Host-platform scenario (`tests/host/`): the whole production
  component, compiled unmodified for ESPHome's `host` platform,
  driven against a fake wall on a PTY — the 4605 mode write is
  checked byte-for-byte against the golden frame and its
  post-write verification is observed end to end; the fake wall
  also plays the furnace (0305/0306/0316 rows per phase) and the
  hub's burner/stage/blower read-back is verified idle, burning
  and commissioning.
