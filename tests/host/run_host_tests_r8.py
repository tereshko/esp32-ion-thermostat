#!/usr/bin/env python3
"""Host-platform scenario tests, R8 (core-fix review item R8,
2026-12-15): loop()/queue behaviour of the production component
on the wire — retransmit, ACK cancellation, queue ordering,
the component-side stale-cache boundary, and a long-run replay
from the real JSONL corpus.

Runs the SAME production build as run_host_tests.py (no YAML or
shim change: the select + pair trigger files are reused) against
an extended fake wall. Exit code 0 = PASS. Real-time by design:
expect ~6 minutes.

What each phase proves (and what it does NOT prove — see the
"Not covered on host" section at the end of the file):

  A. Send once, no blind retransmit (R2 — the pre-R2 version of
     this phase expected WRITE_ATTEMPTS (3) sends; R2 changed
     the spec for row writes to exactly one send, repeat only on
     VERIFY MISMATCH, so the phase was rewritten, not weakened):
     a 4605 mode write with the wall silent must go out exactly
     once, byte-identical, and still be the only frame 12 s
     later (past the old 4 s retransmit points), with no
     "retries left 2/1" in the log. The repeat-on-mismatch half
     of R2 is pinned by run_host_tests.py scenario 10, not here.
  B. ACK is a no-op for row writes (R2): a bare [00] REPLY
     (0x20 -> 0x92) after the first send must leave exactly ONE
     frame of that row — there is no retransmit to cancel, so the
     old "dropping retransmit" log line must NOT appear. The
     wall behaviour (thermostat ACKs a write) is taken from the
     2026-09-30 capture quoted in the component source, not
     invented here.
  C. Queue ordering / no head-of-line block (R2): a 4605 write and
     a 400A pair write queued back-to-back must both go out
     promptly — first sends within 2 s of each other, neither
     waiting for the other's read-back — and stay at exactly one
     send each 12 s later (no blind retransmit).
  D. Stale-cache boundary (the host-testable equivalent of the
     steering law's 900 s BLE gate — NOT the gate itself): with
     400A replies suppressed, the 400A row cache ages past
     MANUAL_WRITE_MAX_CACHE_AGE_MS (90 s) and a pair write must
     be refused with "comfort row cache older than 90 s" and no
     frame; once replies resume and the cache is fresh, the
     same pair must go out and verify. The suppression stays
     under the 5-miss slow-poll drop limit (~3 misses at the
     31 s slow-poll cadence), so the target is not dropped.
  E. Long-run replay: a 60 s slice of the real 2026-10-30
     capture (traces/400a-test-20261030-145554.jsonl,
     19:00:00-19:01:00Z, 645 thermostat<->furnace/ODU frames,
     ~11 frames/s, r8_replay_slice.jsonl) is injected on the
     PTY at its original relative timing while a pair write is
     issued; the write must verify, no write may target any
     register but 4605/400A, and the queue must drain to
     silence afterwards (no further 4605/400A frames in a
     10 s quiet window after the verify).

Not covered on host (explicit, per R8):
  - The steering law's stale-BLE boundary (sensor age crossing
    900 s) and the unsynced-clock gate (SNTP now < 1700000000)
    live in firmware/thermostat.yaml lambdas (the 30 s steering
    tick), NOT in the component and NOT in the host YAML (which
    has no steering tick, no BLE sensor and no sntp_time — only
    the host clock, which is always synced). There is no host
    seam that reaches them. Re-implementing the law in the test
    harness would test the copy, not production, so it is not
    done here. Phase D is the closest host-testable equivalent:
    the component's own 90 s row-cache freshness gate, which is
    the guard the steering tick's writes actually hit.
  - millis() wrap (49.7 days): host millis() is wall-clock and
    cannot be advanced; the JSONL corpus spans ~30 min at most
    (400a-test-20261030-145554: 18:55:55-19:26:39Z), so no
    wrap-region capture exists to replay. The wrap is pinned
    only by the unit suite (known_bugs XFAIL KB_N6).
  - The deferred 10 s manual-row write (defer_manual_row_write_):
    reachable only through write_manual_entry_ with no hold,
    which no host-YAML trigger drives. Untested on host.

Harness notes (learned on the first run of this driver):
  - The 10 s comfort-write rate limit is stamped at enqueue, so
    a pair trigger dropped soon after the previous phase's verify
    is refused once and lost — the driver waits it out
    (wait_pair_rate_limit) before every pair trigger.
  - "400A write verified" / "serves mode 1" are identical log
    strings in every phase, so verify checks snapshot the log
    count before the trigger and require it to increase.
"""

import json
import os
import signal
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import run_host_tests as base  # noqa: E402

WORKDIR = base.WORKDIR
TRIGGER = base.TRIGGER
PAIR_TRIGGER = base.PAIR_TRIGGER
PROGRAM = base.PROGRAM
REPLAY_SLICE = os.path.join(HERE, "r8_replay_slice.jsonl")

ADDR_TSTAT = base.ADDR_TSTAT
ADDR_SAM = base.ADDR_SAM
FUNC_REPLY = base.FUNC_REPLY
FUNC_WRITE = base.FUNC_WRITE
FUNC_READ = base.FUNC_READ

SYSCTRL_ROW_INITIAL = base.SYSCTRL_ROW_INITIAL
COMFORT_ROW = base.COMFORT_ROW


class R8Wall(base.FakeWall):
    """FakeWall plus: write timestamps, one-shot ACK injection,
    400A reply suppression, and a JSONL replay injector."""

    def __init__(self, master_fd):
        super().__init__(master_fd)
        self.write_times = []       # (monotonic_s, Frame) in wire order
        self.ack_once_4605 = False  # arm: ACK the next 4605 write once
        self.acked_4605 = False
        self.suppress_400a = False  # drop 400A poll replies silently

    def handle(self, fr):
        if (fr.func == FUNC_READ and fr.dst == ADDR_TSTAT
                and fr.src == ADDR_SAM and fr.reg == 0x400A
                and self.suppress_400a):
            # Silent: no reply at all, so the poll times out and
            # the row cache ages (a real wall that stopped
            # answering 400A, not an exception).
            with self.lock:
                self.comfort_reads += 1
            return
        super().handle(fr)
        if fr.func == FUNC_WRITE and fr.dst == ADDR_TSTAT:
            with self.lock:
                self.write_times.append((time.monotonic(), fr))
            if (self.ack_once_4605 and not self.acked_4605
                    and fr.reg == 0x4605):
                self.acked_4605 = True
                # Bare [00] REPLY, thermostat -> SAM: the ACK the
                # component's write-ACK handler recognises.
                self.send(base.build_frame(
                    ADDR_SAM, 0x01, ADDR_TSTAT, 0x01, FUNC_REPLY,
                    bytes([0x00])))

    def writes_since(self, mark):
        """(time, Frame) pairs recorded after index `mark`."""
        with self.lock:
            return list(self.write_times[mark:])

    def mark(self):
        with self.lock:
            return len(self.write_times)


class Replayer(threading.Thread):
    """Injects a JSONL replay slice on the PTY at its original
    relative timing. Snoop-only traffic (thermostat <-> furnace /
    ODU); the hub never has to answer it."""

    def __init__(self, wall, path):
        super().__init__(daemon=True)
        self.wall = wall
        self.frames = []
        with open(path) as f:
            for line in f:
                self.frames.append(json.loads(line))
        self.done = threading.Event()

    def run(self):
        t0 = time.monotonic()
        for item in self.frames:
            delay = item["dt_ms"] / 1000.0 - (time.monotonic() - t0)
            if delay > 0:
                time.sleep(delay)
            try:
                self.wall.send(bytes.fromhex(item["frame"]))
            except OSError:
                break
        self.done.set()


def wait_for(cond, timeout, what):
    return base.wait_for(cond, timeout, what)


def last_400a_send_time(wall):
    """Monotonic time of the most recent 400A first-send, or None.
    The 10 s comfort-write rate limit (COMFORT_WRITE_MIN_INTERVAL_MS)
    is stamped at enqueue, ~1 s before the first send, so waiting
    12 s past the last first-send clears it with margin."""
    times = [t for t, w in wall.write_times if w.reg == 0x400A]
    return times[-1] if times else None


def wait_pair_rate_limit(wall):
    last = last_400a_send_time(wall)
    if last is None:
        return
    wait = 12.0 - (time.monotonic() - last)
    if wait > 0:
        time.sleep(wait)


def main(scenario="all"):
    if scenario not in ("all", "queue", "stale", "replay"):
        raise ValueError(f"unknown R8 scenario: {scenario}")
    failures = []

    def check(ok, label):
        print(("PASS " if ok else "FAIL ") + label, flush=True)
        if not ok:
            failures.append(label)

    os.makedirs(WORKDIR, exist_ok=True)
    for p in (TRIGGER, PAIR_TRIGGER, base.FURNACE_TRIGGER, base.ADOPT_TRIGGER, base.FLOOD_TRIGGER):
        if os.path.exists(p):
            os.unlink(p)

    import pty
    master, slave = pty.openpty()
    slave_name = os.ttyname(slave)
    if os.path.islink(base.PTY_LINK) or os.path.exists(base.PTY_LINK):
        os.unlink(base.PTY_LINK)
    os.symlink(slave_name, base.PTY_LINK)

    base.ensure_built()

    wall = R8Wall(master)
    # Seed only the wall, as left by the preceding verified phase. The
    # component's real poll path must populate its own fresh cache.
    if scenario in ("stale", "replay"):
        wall.sysctrl_row[8] = 1
        wall.comfort_row[28:30] = bytes((74, 77) if scenario == "stale" else (75, 78))
    wall.start()

    proc = subprocess.Popen([PROGRAM], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    log = base.LogCollector(proc.stdout)
    log.start()
    try:
        if scenario in ("stale", "replay"):
            ready = wait_for(lambda: wall.sysctrl_reads >= 1 and wall.comfort_reads >= 1,
                             90, "isolated R8 phase initial wall polls")
            check(ready, "isolated R8 phase receives its initial wall rows")
            if not ready:
                print(log.dump_tail())
                return 1
            time.sleep(1.0)
        if scenario in ("all", "queue"):
            # --- Phase A: send once, no blind retransmit (R2) ----
            ok = wait_for(lambda: wall.sysctrl_reads >= 1, 90,
                          "component SYSCTRL 4605 poll")
            check(ok, "A: component polls 4605 and caches the golden row")
            if not ok:
                print(log.dump_tail())
                return 1
            time.sleep(1.0)

            mark_a = wall.mark()
            expected_row = bytearray(SYSCTRL_ROW_INITIAL)
            expected_row[8] = 1  # Heat
            golden = base.build_frame(
                ADDR_TSTAT, 0x01, ADDR_SAM, 0x01, FUNC_WRITE,
                bytes([0x00, 0x46, 0x05]) + bytes(expected_row))
            with open(TRIGGER, "w") as f:
                f.write("Heat\n")
            ok = wait_for(
                lambda: len([1 for _t, w in wall.writes_since(mark_a)
                             if w.reg == 0x4605]) >= 1, 40,
                "one 4605 send")
            check(ok, "A: mode write is sent exactly once with no ACK "
                      "(R2: WRITE_ATTEMPTS=1 for row writes)")
            sends_a = [(t, w) for t, w in wall.writes_since(mark_a)
                       if w.reg == 0x4605]
            check(len(sends_a) == 1,
                  f"A: exactly 1 4605 frame on the bus (saw {len(sends_a)})")
            check(all(w.raw == golden for _t, w in sends_a),
                  "A: the send is byte-identical to golden")
            time.sleep(12)  # past the old 4 s retransmit points, twice over
            sends_a = [(t, w) for t, w in wall.writes_since(mark_a)
                       if w.reg == 0x4605]
            check(len(sends_a) == 1,
                  "A: still exactly 1 frame 12 s later "
                  "(no blind retransmit)")
            check(log.count("TX WRITE 4605 (retries left 2") == 0 and
                  log.count("TX WRITE 4605 (retries left 1") == 0,
                  "A: log shows no retries-left 2/1 (single attempt)")
            ok = wait_for(lambda: log.has(
                "4605 mode write verified: thermostat serves mode 1"), 100,
                "'4605 mode write verified' (mode 1)")
            check(ok, "A: component verifies mode 1 on read-back")

            # --- Phase B: ACK is a no-op for row writes (R2) ------
            mark_b = wall.mark()
            wall.ack_once_4605 = True
            wall.acked_4605 = False
            with open(TRIGGER, "w") as f:
                f.write("Off\n")
            ok = wait_for(
                lambda: any(w.reg == 0x4605 and w.payload[3 + 8] == 3
                            for _t, w in wall.writes_since(mark_b)), 30,
                "4605 Off write frame on the bus")
            check(ok, "B: mode change to Off emits a 4605 write frame")
            time.sleep(12)  # past the 4 s retransmit point, twice over
            sends_b = [(t, w) for t, w in wall.writes_since(mark_b)
                       if w.reg == 0x4605 and w.payload[3 + 8] == 3]
            check(len(sends_b) == 1,
                  f"B: ACK changes nothing: exactly 1 Off frame "
                  f"(saw {len(sends_b)})")
            check(not log.has("WRITE ACK from 20: 4605 acknowledged, "
                              "dropping retransmit"),
                  "B: no 'dropping retransmit' line (nothing to drop — R2)")
            ok = wait_for(lambda: log.has(
                "4605 mode write verified: thermostat serves mode 3"), 100,
                "'4605 mode write verified' (mode 3)")
            check(ok, "B: component verifies mode 3 on read-back")

            # --- Phase C: queue ordering, no head-of-line block --
            ok = wait_for(lambda: wall.comfort_reads >= 1, 90,
                          "component 400A comfort poll")
            check(ok, "C: component polls 400A and caches the golden row")
            if not ok:
                print(log.dump_tail())
                return 1
            time.sleep(1.0)
            mark_c = wall.mark()
            # Verify lines are identical strings across phases, so a
            # bare log.has() would match an earlier phase's line: snapshot
            # the counts and require them to INCREASE for this phase.
            mode1_before = log.count(
                "4605 mode write verified: thermostat serves mode 1")
            pair_before = log.count(
                "400A write verified: thermostat serves the queued row")
            wait_pair_rate_limit(wall)
            # Both triggers within one shim window: the property under
            # test is that BOTH writes go out promptly (neither waits
            # for the other's read-back) and stay at one send each.
            with open(TRIGGER, "w") as f:
                f.write("Heat\n")
            with open(PAIR_TRIGGER, "w") as f:
                f.write("74 77\n")
            ok = wait_for(
                lambda: (len([1 for _t, w in wall.writes_since(mark_c)
                              if w.reg == 0x4605 and w.payload[3 + 8] == 1]) >= 1
                         and len([1 for _t, w in wall.writes_since(mark_c)
                                  if w.reg == 0x400A]) >= 1), 40,
                "both writes sent at least once")
            check(ok, "C: both queued writes go out (one send each, R2)")
            new_c = wall.writes_since(mark_c)
            first_4605 = [t for t, w in new_c
                          if w.reg == 0x4605 and w.payload[3 + 8] == 1][:1]
            first_400a = [t for t, w in new_c if w.reg == 0x400A][:1]
            if first_4605 and first_400a:
                check(abs(first_4605[0] - first_400a[0]) < 2.0,
                      "C: the two first sends land within 2 s of each other")
            else:
                check(False, "C: both first sends present "
                             "(missing sends to compare)")
            time.sleep(12)  # past the old 4 s retransmit points, twice over
            new_c = wall.writes_since(mark_c)
            check(len([1 for _t, w in new_c
                       if w.reg == 0x4605 and w.payload[3 + 8] == 1]) == 1 and
                  len([1 for _t, w in new_c if w.reg == 0x400A]) == 1,
                  "C: still exactly one send each 12 s later "
                  "(no blind retransmit, no head-of-line block)")
            ok = wait_for(lambda: log.count(
                "4605 mode write verified: thermostat serves mode 1")
                > mode1_before, 100,
                "'4605 mode write verified' (mode 1, phase C)")
            check(ok, "C: component verifies mode 1 on read-back")
            ok = wait_for(lambda: log.count(
                "400A write verified: thermostat serves the queued row")
                > pair_before, 100,
                "'400A write verified' (phase C)")
            check(ok, "C: component verifies the 74/77 pair on read-back")

        if scenario in ("all", "stale"):
            # --- Phase D: stale row cache refuses the write ------
            # Component-side analogue of the steering law's 900 s
            # BLE gate (see module docstring): the 90 s cache gate.
            wall.suppress_400a = True
            reads_before = wall.comfort_reads
            # Cache age must pass 90 s. Slow polls keep missing (~3
            # misses at the 31 s cadence — under the 5-miss drop
            # limit), 4605 replies keep the bus healthy, so the
            # refusal below isolates the cache-age gate.
            time.sleep(100)
            check(wall.comfort_reads > reads_before,
                  "D: slow polls kept asking for 400A while replies "
                  "were suppressed")
            mark_d = wall.mark()
            with open(PAIR_TRIGGER, "w") as f:
                f.write("75 78\n")
            time.sleep(8)
            sends_d = [(t, w) for t, w in wall.writes_since(mark_d)
                       if w.reg == 0x400A and w.payload[3 + 28] == 75]
            check(not sends_d,
                  "D: no 400A frame while the row cache is stale (>90 s)")
            check(log.has("400A write refused: comfort row cache older "
                          "than 90 s"),
                  "D: refusal logged with the 90 s cache-age reason")
            wall.suppress_400a = False
            reads_resumed = wall.comfort_reads
            ok = wait_for(lambda: wall.comfort_reads > reads_resumed, 60,
                          "fresh 400A reply after suppression ends")
            check(ok, "D: 400A replies resume and the cache goes fresh")
            time.sleep(1.0)
            mark_d2 = wall.mark()
            pair_before_d = log.count(
                "400A write verified: thermostat serves the queued row")
            wait_pair_rate_limit(wall)
            with open(PAIR_TRIGGER, "w") as f:
                f.write("75 78\n")
            ok = wait_for(
                lambda: any(w.reg == 0x400A and w.payload[3 + 28] == 75
                            for _t, w in wall.writes_since(mark_d2)), 30,
                "400A 75/78 write frame after the cache refreshes")
            check(ok, "D: the same pair goes out once the cache is fresh")
            ok = wait_for(lambda: log.count(
                "400A write verified: thermostat serves the queued row")
                > pair_before_d, 100,
                "'400A write verified' (phase D)")
            check(ok, "D: component verifies the 75/78 pair on read-back")

        if scenario in ("all", "replay"):
            # --- Phase E: long-run replay under load -------------
            # The 10 s comfort-write rate limit is stamped at enqueue:
            # phase D's write may be under 10 s old when its verify
            # lands, so clear the limit BEFORE starting the replay —
            # otherwise the 76/79 trigger is refused once and lost
            # (first run of this driver failed exactly this way).
            wait_pair_rate_limit(wall)
            pair_before_e = log.count(
                "400A write verified: thermostat serves the queued row")
            replayer = Replayer(wall, REPLAY_SLICE)
            replayer.start()
            time.sleep(5)  # replay traffic flowing (~11 frames/s)
            mark_e = wall.mark()
            with open(PAIR_TRIGGER, "w") as f:
                f.write("76 79\n")
            ok = wait_for(
                lambda: any(w.reg == 0x400A and w.payload[3 + 28] == 76
                            for _t, w in wall.writes_since(mark_e)), 30,
                "400A 76/79 write frame during the replay")
            check(ok, "E: pair write goes out during the replay")
            ok = wait_for(lambda: log.count(
                "400A write verified: thermostat serves the queued row")
                > pair_before_e, 100,
                "'400A write verified' (phase E)")
            check(ok, "E: component verifies the 76/79 pair during replay")
            replayer.done.wait(timeout=90)
            check(replayer.done.is_set(),
                  "E: the 60 s / 645-frame replay slice played to the end")
            check(proc.poll() is None,
                  "E: component process still alive after the replay")
            # Queue drained to silence: after the verify, retransmits
            # finish within 8 s; a further 10 s must add no frames.
            time.sleep(15)
            quiet_mark = wall.mark()
            time.sleep(10)
            check(not wall.writes_since(quiet_mark),
                  "E: no further 4605/400A frames in the quiet window "
                  "(queue drained)")

        # Final wall contract over the whole run.
        other = [w for _t, w in wall.write_times
                 if w.reg not in (0x4605, 0x400A)]
        check(not other, "no writes to registers other than 4605/400A "
                         f"over the whole run (saw: {[hex(w.reg) for w in other]})")
    finally:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        wall.stop_flag = True

    if failures:
        print(f"\n{len(failures)} check(s) FAILED")
        print(log.dump_tail())
        return 1
    print("\nAll R8 host scenario checks PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "all"))
