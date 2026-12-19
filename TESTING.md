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

## CI scheduling and caches

Feature branches are verified through pull requests, including every update to
an open PR. Push checks run on `main` so each merge commit gets a fresh full
verification. Superseded PR runs cancel; the release workflow still runs on
main. The PTY workflow retains its existing node-path filters and also watches
its setup dependencies.

PR checks run the long PTY drivers as independent real-time groups:
`run.sh basic|repeat|flood|races` and `run_r8.sh queue|stale|replay`.
Each isolated job uses its own wall emulator and starts from the served
row left by the preceding phase, which the production component must
poll before the scenario begins. All original waits and assertions are
retained. The full serial drivers (`run.sh` and `run_r8.sh` with no
arguments) continue to run on main, preserving checks across phase
boundaries and the full-run wall contract. The four other PTY jobs
continue on both PRs and main.

CI caches pinned Python downloads, ESP-IDF/PlatformIO toolchains, and compiler
objects. Every job still executes its own tests, builds and artifact checks;
no test results, firmware outputs or generated project directories are restored
as completed checks. The clean firmware-package build still starts in a newly
extracted ZIP directory and uses the compiler's content-checked object cache.
Cache keys include toolchain inputs and compiler object caches validate source
and flags. The panel ELF is linked again on CI's fresh checkout, and the build
requires the ROM symbol guard to report success for both environments. On a
cache miss the same commands build from scratch.

## What the suite covers

- Frame codec and CRC against real captured frames.
- Table 400A activity-row layout (manual slot offsets, fan encoding).
- Table 4605 mode encoding (0 auto / 1 heat / 2 cool / 3 off / 4 fan only)
  and its mapping to the emulator `set_mode` encoding (3 and 4 swapped).
- Nursery steering law (D12): setpoint pair as a pure function of state and
  target, start/stop thresholds.
- Cache freshness semantics: a write never refreshes a row's timestamp.
- Write guards: deadband, rate limit, bus-health gate.
- Fan circulation ownership: ownership is claimed only on a
  read-back-verified LOW write and dropped only on a
  read-back-verified AUTO restore (or when the byte no longer
  holds our Low) — a refused restore keeps ownership and
  retries next tick. (R2: a merely queued write never settles
  ownership; the YAML adapter passes the machine a 1 only once
  the wall serves the byte.)
- Furnace operating state: the 0316 heat-stage decode (0/1/2)
  and the 0306 burner word (02 A8 = burning) gated on the
  steady-state 0305 marker — including the commissioning
  transient, where the same 02 A8 word must read as OFF.
- CI compile gate (`.github/workflows/esphome-compile.yml`): the
  node firmware must compile on every PR update and push to main, dummy secrets.
- Host-platform scenario (`tests/host/`): the whole production
  component, compiled unmodified for ESPHome's `host` platform,
  driven against a fake wall on a PTY — the 4605 mode write is
  checked byte-for-byte against the golden frame and its
  post-write verification is observed end to end; the fake wall
  also plays the furnace (0305/0306/0316 rows per phase) and the
  hub's burner/stage/blower read-back is verified idle, burning
  and commissioning. Read-back repeat (R2): with the wall
  refusing 400A writes, a pair write goes out exactly once, the
  next reply logs VERIFY MISMATCH, the component repeats only
  then, and once a repeat lands and verifies, no further 400A
  frame appears.
- Post-write read-back (R2): a 400A/4605 row write is sent
  exactly once and repeated only when the next poll reply does
  not contain the written bytes (VERIFY MISMATCH), at most once
  per 45 s per row; the verification compares only the bytes
  the write changed. Fan-circulation ownership and the dead-man
  "handled" flag settle only on a verified read-back, never on
  a queued write. Pinned by `tests/test_verify_repeat.cpp` and
  the host scenario. PR #50 (2026-12-16) tightened three seams:
  the verification arms at enqueue but judges a reply only once
  the drain marked the write sent, and a TX-dropped write
  disarms its verification (host scenario 5: bus flood, queued
  write, drop disarm); the repeat row must pass R4 validation
  and the 3 °F deadband on the pair it creates, or it is refused
  and the verification disarmed (pinned by
  `tests/test_verify_fixes.cpp`); the circulation tick settles
  on the served row too and times a park out after 120 s, and
  the dead-man "handled" check requires the current cached pair
  to agree with the last verification (YAML lambdas, not
  host-testable — verified by re-reading).
- RMW base-row validation (R4): before any full-row
  read-modify-write the cached base row must be exactly 35
  bytes, hold no embedded valid frame (glued frame), and keep
  every structured byte in range (comfort 40–99 °F / 9–74
  half-degrees °C, fan 0–3, SYSCTRL mode 0–4). Pinned by
  `tests/test_rmw_validation.cpp`.
- Core fixes F1–F5: exact 35-byte rows only (short/long rows
  refused), 64-bit monotonic timestamps, TX-time verdict
  (queue age ≤30 s), no poll-miss row discard, REG? bus-busy
  gate. Pinned by `tests/test_core_fixes.cpp` and
  `tests/test_write_guards.cpp`.
- Nursery sensor plausibility (B7): readings outside −10…50 °C
  are discarded (bounds inclusive); on discard the law writes
  nothing and the reason is `kOutOfRange`. Pinned by
  `tests/test_steering2.cpp` (`steer_b7_*`).
- Steering visibility (R1): the eight status reasons and their
  display strings (`steer_status_text`), boot-line state.
  Pinned by `tests/test_steering2.cpp`.
- Dead-man vs steering (R3): the dead-man stands down while
  steering is live with a usable sensor, without spending its
  once-per-outage shot; it still rescues when the law is silent.
  Pinned by `tests/test_deadman_steering.cpp` and the
  `regr_deadman_steering_*` model tests in
  `tests/test_regression.cpp`.
- Log ring buffer (R7): 100 lines × 120 bytes, RAM budget
  pinned by test; only `steering` / `InfinitESP` tags are
  captured. Pinned by `tests/test_log_ring.cpp`.
- PTY/replay shell tests (R8): `tests/host/run_r8.sh` drives
  the unmodified component over a PTY against the JSONL corpus
  — row writes go out exactly once with no blind retransmit
  (R2: phases A/B/C were rewritten when R2 removed the 3×
  retransmit for row writes; the repeat-on-mismatch half of R2
  is pinned by the host scenario, not here), ACK is a no-op
  for row writes, queue order with no head-of-line block,
  90 s cache gate, 645-frame replay with no CRC failures.
- Config guard (R6): `bus_jsonl.uart_id` must not be the bus
  UART — config-time schema failure and boot-time pointer
  check. Pinned by `tests/test_bus_jsonl_guard.py` (7 tests).

Current counts (2026-12-15, combined node release, after the
rebase onto main at PR #45): unit suite **327 tests / 35,374
checks / 0 failed** (main `run_tests` binary; the panel
service / OTA / reset binaries add 22 + 32 + 8 checks, also
green); host scenario all checks passed; R8 replay driver
29/29; config-guard suite 7/7; known-bugs suite OK (4 tests,
3 expected failures).

## Automation and scheduler integration tests

- `bash tests/integration/run.sh` uses PyYAML, Jinja2, and a C++17
  compiler. It runs the production circulation lambda against simulated
  read-backs and renders the production Home Assistant period script
  against a simulated setpoint service. Schedule tests include partial
  application and convergence when the period is reapplied.
- `bash tests/host/run_scheduler.sh` uses the same ESPHome host
  dependencies as the other PTY scenarios. It makes multiple
  senders due together and checks the transmit count of each
  loop pass and the frame bytes on the PTY.

Additional host coverage:

- The dead-man suite compiles the production heartbeat setter and
  timeout lambda together. It covers rearming, steering, refusal,
  malformed read-back, and settling once per outage.
- `bash tests/host/run_offsets.sh` builds the production offset
  entities and boot actions on ESPHome host and performs process
  restarts with the same preference storage.
- `bash tests/host/run_units.sh` checks SAM replies and pushes,
  passive and fixed units, comfort write guards, and diagnostic
  frame size and CRC over a PTY.

- `bash tests/host/run_round3.sh` exercises reply attribution, diagnostic
  timeouts on a busy bus, pinned notifications, and 400A confirmation
  from the production parser and main loop. Unit tests also cover
  overlapping writes and unsolicited read-backs.
