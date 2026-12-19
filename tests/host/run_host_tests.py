#!/usr/bin/env python3
"""Host-platform scenario tests for the infinitesp hub (unit tests
stage 2 — see TESTING.md and README.md in this directory).

Runs the PRODUCTION infinitesp component, compiled unmodified for
the ESPHome `host` platform, against a fake wall on a PTY. The
wall answers the component's polls with rows taken from real bus
captures and adopts written rows the way the real wall does.

Scenario (mode write, end to end):
  1. The component slow-polls SYSCTRL 4605; the wall serves the
     golden row from traces/4605-test-2026-12-01 (byte 8 = 3, off).
  2. The driver drops a trigger file; the test YAML's interval
     performs the "HVAC Mode" template select call with "Heat" —
     the same set_action path a Home Assistant select call takes —
     which calls hub.set_sysctrl_mode(1).
  3. The write frame the component emits on the PTY must equal,
     byte for byte, the golden frame: full 35-byte read-modify-
     write of the served row with ONLY byte 8 changed (3 -> 1),
     func 0x0C, 0x92 -> 0x20, valid CRC.
  4. The wall adopts the written row; the next 4605 poll reply
     serves byte 8 = 1 and the component must log
     "4605 mode write verified" and never "VERIFY MISMATCH".
  5. Guard rail for the whole run: the component must not emit a
     write to any thermostat register other than 4605 and 400A.

Scenario (steering pair write, end to end — the furnace's answer):
  6. The wall serves the golden 400A comfort row (manual activity
     4: heat 72 / cool 83, bytes 28/29) and the component caches it.
  7. The driver drops a pair trigger file "74 77"; the test YAML's
     interval calls hub.write_activity_pair(4, 74, 77) — the same
     guarded transport the steering tick uses, with a fixed valid pair. The emitted
     write frame must equal, byte for byte, the golden frame: full
     35-byte RMW of the served row with ONLY bytes 28/29 changed.
  8. The wall adopts the row — the emulated furnace's answer — and
     the next 400A poll reply serves heat 74 / cool 77; the
     component must log "400A write verified" (and never
     "VERIFY MISMATCH", never a guard refusal). This is the
     read-back proof the steering law's pair reached the wall and
     stuck. The pure law itself (sensor -> state -> pair) is
     pinned by tests/test_steering.cpp; together the two stages
     cover the whole chain sensor -> law -> write-core -> bus ->
     wall -> read-back.

Scenario (furnace operating state, end to end):
  9. The wall also plays the furnace: every 2 s it emits the
     thermostat<->furnace traffic the hub passively snoops — a
     0305 demand write (0x20 -> 0x44), a 0306 status reply and a
     0316 config reply (0x44 -> 0x20) — all rows golden vectors
     from the real captures. The driver switches the furnace
     script through three phases with a trigger file and checks
     the hub's 5 s "FURNACE STATE" log line each time:
       idle:          0305 steady idle, 0306 idle, 0316 stage 0
                      -> burner=0 stage=0 rpm=0
       burning:       0305 steady stage-2 heat, 0306 02 A8 at
                      1304 RPM / 1617 CFM, 0316 stage 2
                      -> burner=1 stage=2 rpm=1304
       commissioning: 0305 [11]=0x00, 0306 02 A8 (the power-up
                      default word), 0316 stage 0
                      -> burner=0 stage=0 rpm=0 — the demand
                      gate suppresses the false burner.
     This is the read-back proof the stage/burner decodes work
     on the wire, not just in the unit tests: the pure decoders
     are pinned by tests/test_furnace_state.cpp; this stage
     covers snooping -> store -> getter -> log.

Scenario (read-back repeat, end to end — R2):
  10. The driver switches the wall to REFUSE 400A writes: it
      records them but keeps serving the old row (74/77). A
      fresh pair write (75/78) must go out EXACTLY once — no
      frame may appear after the first until the next 400A
      reply proves the write did not land (the old code sent
      two blind retransmits at +4 s / +8 s). That reply must
      log "400A write VERIFY MISMATCH", and only then may a
      repeat frame appear — the same golden frame, at most one
      per 45 s. The driver flips the wall back to adopting the
      moment it sees a repeat; once a repeat lands, the next
      reply must log "400A write verified" and no further 400A
      frame may appear for 15 s: a verified write is never
      repeated. The 4605 mode write from scenario 1 must also
      still be exactly one frame. The pure repeat decision
      (masked comparison, 45 s throttle, stale-OK rule) is
      pinned by tests/test_verify_repeat.cpp; this stage covers
      the component wiring — single send, mismatch-triggered
      repeat, no repeat after verification.

Scenario (deferred verification, end to end — C1, build 60):
  10b. The wall refuses 400A writes again; write A (76/79)
      goes out once, then write B (77/80) is issued within
      the same poll interval — past the 10 s rate limit,
      before the next 400A reply judges A. B must park in
      the deferred verification slot (log line
      "verification deferred") and must NOT cancel A's R2
      repeat: after the mismatch, a repeat frame for A must
      appear, byte-identical to A's golden frame. The wall
      then adopts: A's repeat lands and verifies, B's
      deferred verification activates, B mismatches and
      repeats, and the wall ends serving 77/80. The pure
      slot decision is pinned by the deferred arming in
      write_comfort_bytes_(); this stage covers the
      component wiring — deferred arming, repeat survival,
      activation on settle.

Scenario (queued write, end to end — PR #50, issue 1):
  11. The driver floods the bus (400A replies every ~15 ms, so
      the bus never idles 50 ms and the retransmit drain cannot
      send) and arms a fresh pair write (76/79) while flooded.
      The flood first serves the current row (75/78) so the write
      arms as a real write; once the queued log is seen, the flood
      switches to serving the armed pair. Those replies must NOT
      log "400A write verified": the write never left the node.
      After ~40 s the queued write is stale (>30 s queue age);
      when the flood stops, the drain must drop it and log
      "400A verification disarmed". The next real poll reply (the
      wall still serves 75/78) must neither verify the dropped
      write nor resurrect it with a repeat — no further 400A
      frame may appear. The pure repeat validation is pinned by
      tests/test_verify_fixes.cpp; this stage covers the
      component wiring — sent flag, drop disarm.

Exit code 0 = PASS. Real-time by design (the component's poll
cadences are wall-clock): expect ~6-8 minutes.
"""

import os
import pty
import re
import select
import signal
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
YAML = os.path.join(HERE, "infinitesp-host-test.yaml")
PROGRAM = os.path.join(
    HERE, ".esphome", "build", "infinitesp-host-test",
    ".pioenvs", "infinitesp-host-test", "program")
ESPHOME = os.path.expanduser("~/workspace/.venv-esphome/bin/esphome")

WORKDIR = "/tmp/infinitesp-host-test"
PTY_LINK = "/tmp/infinitesp-uart-pty"
TRIGGER = os.path.join(WORKDIR, "select_trigger")
PAIR_TRIGGER = os.path.join(WORKDIR, "pair_trigger")
FURNACE_TRIGGER = os.path.join(WORKDIR, "furnace_trigger")
ADOPT_TRIGGER = os.path.join(WORKDIR, "adopt_trigger")
FLOOD_TRIGGER = os.path.join(WORKDIR, "flood_trigger")

ADDR_TSTAT = 0x20
ADDR_IDU = 0x44
ADDR_SAM = 0x92
FUNC_READ = 0x0B
FUNC_REPLY = 0x06
FUNC_WRITE = 0x0C
FUNC_EXCEPTION = 0x15

# --- Golden wall data (real captures; see traces/ in the dev workspace) ---
# SYSCTRL 4605 row as served by the wall on 2026-12-01
# (traces/4605-test-2026-12-01/original-4605.txt). Byte 8 = 3 (off).
SYSCTRL_ROW_INITIAL = bytes.fromhex(
    "011E00000400FF02035A00000000000000000000010302000B01001616161616161600")
# Comfort row 400A as served on 2026-10-30
# (traces/400a-test-20261030-145554.jsonl, reply 20 -> 92).
COMFORT_ROW = bytes.fromhex(
    "444C0044891E1E3C50004F001E1E444C0044891E1E444C0044891E1E48530044891E1E")
# 3B02 / 3B03 rows exactly as served to the SAM seat in the same
# captures (the diagnostic-seat replies carry zeroed rows there).
ROW_3B02 = bytes(29)
ROW_3B03 = bytes(150)

# --- Golden furnace data (real captures; see traces/ in the dev
# workspace). Each phase is (0305 demand write, 0306 status
# reply, 0316 config reply) — the same rows pinned by
# tests/test_furnace_state.cpp. ---
# idle: segment 06 17:16 UTC — steady demand, blower stopped.
FURNACE_IDLE = (
    bytes.fromhex("000000000000000000000078"),
    bytes.fromhex("010000000000C808CA00"),
    bytes.fromhex("000000000000020000780100036B"))
# burning: segment 06 17:20:49-56 UTC — stage-2 demand (CFM
# 1617), 0306 word 02 A8 at 1304 RPM / 1617 CFM, 0316 stage 2.
FURNACE_BURNING = (
    bytes.fromhex("020000000651000000000078"),
    bytes.fromhex("010518065102A808CA18"),
    bytes.fromhex("02000000065102BB2E780100036B"))
# commissioning: the power-up default — demand marker 0x00
# (coldstart 1F write, 16:57:57 UTC), 0306 word 02 A8 with the
# blower stopped (segment 06 17:19:52 row shape), 0316 stage 0.
# A burner lit with the blower stopped is impossible, so the
# 02 A8 word here is the default, not a burner — the demand
# gate must read it as OFF.
FURNACE_COMMISSIONING = (
    bytes.fromhex("000000000000000000000000"),
    bytes.fromhex("010000055802A808CA00"),
    bytes.fromhex("000000000000020000780100036B"))
FURNACE_PHASES = {
    "idle": FURNACE_IDLE,
    "burning": FURNACE_BURNING,
    "commissioning": FURNACE_COMMISSIONING,
}
FURNACE_EXPECTED = {
    "idle": "FURNACE STATE burner=0 stage=0 rpm=0",
    "burning": "FURNACE STATE burner=1 stage=2 rpm=1304",
    "commissioning": "FURNACE STATE burner=0 stage=0 rpm=0",
}

MODE_HEAT = 1


def crc16(data: bytes) -> int:
    """Modbus CRC-16, init 0x0000, reflected poly 0xA001 — the
    core's bus_crc16 (infinitesp_core.h)."""
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def build_frame(dst, dst_bus, src, src_bus, func, payload: bytes) -> bytes:
    frame = bytes([dst, dst_bus, src, src_bus, len(payload), 0, 0, func]) + payload
    crc = crc16(frame)
    return frame + bytes([crc & 0xFF, (crc >> 8) & 0xFF])


class Frame:
    def __init__(self, raw: bytes):
        self.raw = raw
        self.dst, self.dst_bus, self.src, self.src_bus = raw[0], raw[1], raw[2], raw[3]
        self.func = raw[7]
        self.payload = raw[8:-2]

    @property
    def reg(self):
        if len(self.payload) >= 3:
            return (self.payload[1] << 8) | self.payload[2]
        return None

    def __repr__(self):
        return (f"<Frame {self.src:02X}->{self.dst:02X} func={self.func:02X} "
                f"reg={self.reg if self.reg is None else format(self.reg, '04X')} "
                f"len={len(self.payload)}>")


class FakeWall(threading.Thread):
    """Answers the component's polls like the Ion wall does."""

    def __init__(self, master_fd):
        super().__init__(daemon=True)
        self.fd = master_fd
        self.buf = bytearray()
        self.lock = threading.Lock()
        self.sysctrl_row = bytearray(SYSCTRL_ROW_INITIAL)
        self.comfort_row = bytearray(COMFORT_ROW)
        self.writes = []            # every WRITE frame addressed to 0x20
        self.sysctrl_reads = 0      # 4605 reads seen from the SAM seat
        self.comfort_reads = 0      # 400A reads seen from the SAM seat
        self.stop_flag = False
        # R2 scenario: whether the wall adopts 400A writes. The
        # driver switches this off with the adopt trigger file to
        # prove the component repeats only on a VERIFY MISMATCH.
        self.adopt_comfort = True
        self.short_comfort_after_write = False
        self.comfort_reply_size = 35
        self.hold_next_comfort_reply = False
        self.held_comfort_reply = None
        # Furnace script (scenario 3): the wall plays the furnace
        # too, emitting the thermostat<->furnace traffic the hub
        # passively snoops. Starts idle; the driver switches the
        # phase with the furnace trigger file.
        self.furnace_phase = "idle"
        self.next_furnace_emit = time.time() + 1.0
        # Scenario 5 (PR #50, issue 1): bus flood. While flooding,
        # the wall serves 400A replies for a given pair every
        # ~15 ms, so the bus never idles 50 ms and the component's
        # retransmit drain cannot send a queued write. Set with
        # the flood trigger file ("HEAT COOL SECONDS").
        self.flood_until = 0.0
        self.flood_row = None
        self.flood_started_at = 0.0
        self.flood_emitted = 0
        self.next_flood_emit = 0.0

    def _poll_furnace_trigger(self):
        if not os.path.exists(FURNACE_TRIGGER):
            return
        try:
            with open(FURNACE_TRIGGER) as f:
                phase = f.read().strip()
            os.unlink(FURNACE_TRIGGER)
        except OSError:
            return
        if phase in FURNACE_PHASES:
            with self.lock:
                self.furnace_phase = phase

    def _emit_furnace(self):
        # One round of furnace traffic, as the real bus carries
        # it: the thermostat's 0305 demand write (0x20 -> 0x44),
        # then the furnace's 0306 status and 0316 config replies
        # (0x44 -> 0x20). The hub never initiates these — it
        # only snoops them — so the wall must generate them.
        with self.lock:
            demand, status, config = FURNACE_PHASES[self.furnace_phase]
        self.send(build_frame(ADDR_IDU, 0x01, ADDR_TSTAT, 0x01, FUNC_WRITE,
                              bytes([0x00, 0x03, 0x05]) + demand))
        self.send(build_frame(ADDR_TSTAT, 0x01, ADDR_IDU, 0x01, FUNC_REPLY,
                              bytes([0x00, 0x03, 0x06]) + status))
        self.send(build_frame(ADDR_TSTAT, 0x01, ADDR_IDU, 0x01, FUNC_REPLY,
                              bytes([0x00, 0x03, 0x16]) + config))

    def _poll_adopt_trigger(self):
        # R2 scenario: "off" stops the wall adopting 400A writes
        # (it still records them); "on" resumes adoption.
        if not os.path.exists(ADOPT_TRIGGER):
            return
        try:
            with open(ADOPT_TRIGGER) as f:
                mode = f.read().strip()
            os.unlink(ADOPT_TRIGGER)
        except OSError:
            return
        if mode in ("off", "on"):
            with self.lock:
                self.adopt_comfort = (mode == "on")

    def _poll_flood_trigger(self):
        # Scenario 5: "HEAT COOL SECONDS" starts a bus flood
        # serving 400A replies for that pair for SECONDS. The
        # flood row is the pair the driver is about to arm as a
        # write — the replies must serve the armed bytes, so a
        # component that judges replies before the write is sent
        # "verifies" a write that never left the node.
        if not os.path.exists(FLOOD_TRIGGER):
            return
        try:
            with open(FLOOD_TRIGGER) as f:
                parts = f.read().strip().split()
            os.unlink(FLOOD_TRIGGER)
        except OSError:
            return
        if len(parts) != 3:
            return
        try:
            heat, cool, seconds = int(parts[0]), int(parts[1]), float(parts[2])
        except ValueError:
            return
        with self.lock:
            row = bytearray(self.comfort_row)
            row[28] = heat
            row[29] = cool
            self.flood_row = bytes(row)
            self.flood_until = time.time() + seconds
            self.flood_started_at = time.time()
            self.flood_emitted = 0
            self.next_flood_emit = 0.0

    def _emit_flood_reply(self):
        # One unsolicited 400A reply, thermostat -> SAM, serving
        # the flood row. The component stores it like any poll
        # reply — which is exactly the point: while the queued
        # write is still waiting for a free bus, these replies
        # must not count as its verification.
        with self.lock:
            row = self.flood_row
        if row is None:
            return
        self.flood_emitted += 1
        self.send(build_frame(ADDR_SAM, 0x01, ADDR_TSTAT, 0x01, FUNC_REPLY,
                              bytes([0x00, 0x40, 0x0A]) + row))

    def _maybe_emit_furnace(self):
        self._poll_furnace_trigger()
        self._poll_adopt_trigger()
        self._poll_flood_trigger()
        now = time.time()
        if now >= self.next_furnace_emit:
            self._emit_furnace()
            self.next_furnace_emit = now + 2.0

    def send(self, frame_bytes: bytes):
        os.write(self.fd, frame_bytes)

    def reply(self, req: Frame, data: bytes):
        payload = bytes([0x00, req.payload[1], req.payload[2]]) + data
        self.send(build_frame(ADDR_SAM, 0x01, ADDR_TSTAT, 0x01, FUNC_REPLY, payload))

    def exception(self, req: Frame, code=0x04):
        payload = bytes([0x00, req.payload[1], req.payload[2], code])
        self.send(build_frame(ADDR_SAM, 0x01, ADDR_TSTAT, 0x01, FUNC_EXCEPTION, payload))

    def handle(self, fr: Frame):
        if fr.func == FUNC_READ and fr.dst == ADDR_TSTAT and fr.src == ADDR_SAM:
            reg = fr.reg
            if reg == 0x4605:
                with self.lock:
                    self.sysctrl_reads += 1
                    data = bytes(self.sysctrl_row)
                self.reply(fr, data)
            elif reg == 0x3B02:
                self.reply(fr, ROW_3B02)
            elif reg == 0x3B03:
                self.reply(fr, ROW_3B03)
            elif reg == 0x400A:
                with self.lock:
                    self.comfort_reads += 1
                    data = bytes(self.comfort_row[:self.comfort_reply_size])
                    if self.hold_next_comfort_reply:
                        self.hold_next_comfort_reply = False
                        self.held_comfort_reply = (fr, data)
                        return
                self.reply(fr, data)
            else:
                # Absent table on real hardware: FUNC 0x15 code 0x04.
                self.exception(fr)
        elif fr.func == FUNC_WRITE and fr.dst == ADDR_TSTAT:
            with self.lock:
                self.writes.append(fr)
                if fr.reg == 0x4605 and len(fr.payload) >= 3 + 35:
                    # The wall adopts the written row and serves it back.
                    self.sysctrl_row = bytearray(fr.payload[3:3 + 35])
                elif fr.reg == 0x400A and len(fr.payload) >= 3 + 35:
                    # Same for the comfort row: the emulated furnace
                    # adopts the written pair and serves it back on
                    # the next 400A poll (scenario 2 read-back) —
                    # unless the R2 scenario switched adoption off,
                    # in which case the write is recorded but the
                    # old row keeps being served (VERIFY MISMATCH).
                    if self.adopt_comfort:
                        self.comfort_row = bytearray(fr.payload[3:3 + 35])
                    if self.short_comfort_after_write:
                        self.short_comfort_after_write = False
                        self.comfort_reply_size = 31
        # Reads from the 0x93 discovery seat and everything else:
        # the wall stays silent, as it does for a foreign poller.

    def run(self):
        while not self.stop_flag:
            self._maybe_emit_furnace()
            now = time.time()
            # While flooding, a 400A reply every ~10 ms keeps the
            # bus busy (the component's drain needs 50 ms of idle
            # before it sends). The select timeout shrinks with it
            # so the flood cadence holds. 10 ms, not 15: the 15 ms
            # cadence (PR #50, ex 20 ms) flaked in CI on 2026-12-19
            # — the runner sustained only ~19 ms (2616 frames in
            # 50.6 s), so the 3x margin to the 50 ms gate was not
            # there in practice, scheduling jitter opened a gap,
            # and the drain fired a queued write through it before
            # the wall's newer row was observed. The same commit
            # passed the same job 7 s earlier, so this is the
            # rig's timing, not the component: the drop logic
            # itself is unchanged and still drops on a newer row.
            if now < self.flood_until:
                if now >= self.next_flood_emit:
                    self._emit_flood_reply()
                    self.next_flood_emit = now + 0.010
                timeout = 0.005
            else:
                timeout = 0.2
            r, _, _ = select.select([self.fd], [], [], timeout)
            if not r:
                continue
            try:
                chunk = os.read(self.fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            self.buf += chunk
            self.drain()

    def drain(self):
        while True:
            fr = self.try_parse()
            if fr is None:
                return
            self.handle(fr)

    def try_parse(self):
        # Resync like the component's parser: slide until a frame
        # with a valid CRC lines up.
        while len(self.buf) >= 10:
            plen = self.buf[4]
            total = 8 + plen + 2
            if len(self.buf) < total:
                return None
            cand = bytes(self.buf[:total])
            if crc16(cand[:-2]) == (cand[-2] | (cand[-1] << 8)):
                del self.buf[:total]
                return Frame(cand)
            del self.buf[0]
        return None


class LogCollector(threading.Thread):
    def __init__(self, stream):
        super().__init__(daemon=True)
        self.stream = stream
        self.lines = []
        self.lock = threading.Lock()

    def run(self):
        ansi = re.compile(r"\x1b\[[0-9;]*m")
        for raw in self.stream:
            line = ansi.sub("", raw.decode("utf-8", "replace")).rstrip()
            with self.lock:
                self.lines.append(line)

    def has(self, needle: str) -> bool:
        with self.lock:
            return any(needle in ln for ln in self.lines)

    def count(self, needle: str) -> int:
        with self.lock:
            return sum(1 for ln in self.lines if needle in ln)

    def last_matching(self, needle: str):
        with self.lock:
            for ln in reversed(self.lines):
                if needle in ln:
                    return ln
        return None

    def dump_tail(self, n=25):
        with self.lock:
            return "\n".join(self.lines[-n:])

    def snapshot(self):
        with self.lock:
            return list(self.lines)


def wait_for(cond, timeout, what):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if cond():
            return True
        time.sleep(0.2)
    print(f"TIMEOUT waiting for: {what}")
    return False


def ensure_built():
    """Compile the host build if the binary is missing or stale."""
    stale = not os.path.exists(PROGRAM)
    if not stale:
        newest = 0
        for root, _dirs, files in os.walk(os.path.join(REPO, "firmware", "components")):
            for f in files:
                newest = max(newest, os.path.getmtime(os.path.join(root, f)))
        for f in ("infinitesp-host-test.yaml", "host_test_shim.h"):
            newest = max(newest, os.path.getmtime(os.path.join(HERE, f)))
        stale = newest > os.path.getmtime(PROGRAM)
    if stale:
        print("Building host test program (esphome compile)...")
        r = subprocess.run([ESPHOME, "compile", "infinitesp-host-test.yaml"],
                           cwd=HERE, capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout[-3000:])
            print(r.stderr[-3000:])
            raise SystemExit("host build failed")
        print("Build OK.")


def main():
    failures = []

    def check(ok, label):
        print(("PASS " if ok else "FAIL ") + label)
        if not ok:
            failures.append(label)

    os.makedirs(WORKDIR, exist_ok=True)
    if os.path.exists(TRIGGER):
        os.unlink(TRIGGER)
    if os.path.exists(PAIR_TRIGGER):
        os.unlink(PAIR_TRIGGER)
    if os.path.exists(FURNACE_TRIGGER):
        os.unlink(FURNACE_TRIGGER)
    if os.path.exists(ADOPT_TRIGGER):
        os.unlink(ADOPT_TRIGGER)
    if os.path.exists(FLOOD_TRIGGER):
        os.unlink(FLOOD_TRIGGER)

    master, slave = pty.openpty()
    slave_name = os.ttyname(slave)
    if os.path.islink(PTY_LINK) or os.path.exists(PTY_LINK):
        os.unlink(PTY_LINK)
    os.symlink(slave_name, PTY_LINK)

    ensure_built()

    wall = FakeWall(master)
    wall.start()

    proc = subprocess.Popen([PROGRAM], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    log = LogCollector(proc.stdout)
    log.start()
    try:
        # 1. The component polls 4605 and the wall's golden row lands.
        ok = wait_for(lambda: wall.sysctrl_reads >= 1, 90,
                      "component SYSCTRL 4605 poll")
        check(ok, "component polls 4605 and caches the golden row")
        if not ok:
            print(log.dump_tail())
            return 1
        time.sleep(1.0)  # let the reply land in the cache

        # 2. Trigger "Heat" through the template select (HA's path).
        expected_row = bytearray(SYSCTRL_ROW_INITIAL)
        expected_row[8] = MODE_HEAT
        golden = build_frame(ADDR_TSTAT, 0x01, ADDR_SAM, 0x01, FUNC_WRITE,
                             bytes([0x00, 0x46, 0x05]) + bytes(expected_row))
        with open(TRIGGER, "w") as f:
            f.write("Heat\n")

        # 3. The emitted write frame must equal the golden frame.
        ok = wait_for(lambda: any(w.reg == 0x4605 for w in wall.writes), 30,
                      "4605 write frame on the bus")
        check(ok, "mode change emits a 4605 write frame")
        mode_writes = [w for w in wall.writes if w.reg == 0x4605]
        if mode_writes:
            check(all(w.raw == golden for w in mode_writes),
                  "write frame is byte-identical to golden (full-row RMW, "
                  "only byte 8 changed, CRC valid)")

        # 4. The wall now serves mode 1; the component must verify.
        ok = wait_for(lambda: log.has("4605 mode write verified: "
                                      "thermostat serves mode 1"), 100,
                      "'4605 mode write verified' log line")
        check(ok, "component verifies the write against the next 4605 reply")
        check(not log.has("4605 mode write VERIFY MISMATCH"),
              "no VERIFY MISMATCH logged")
        check(not log.has("4605 write refused"),
              "no guard refused the mode write")

        # 5. Wall contract: no writes to any register but 4605/400A.
        other = [w for w in wall.writes if w.reg not in (0x4605, 0x400A)]
        check(not other, "no writes to registers other than 4605/400A "
                         f"(saw: {[hex(w.reg) for w in other]})")

        # 6. Steering pair write: wait until the component has
        # polled 400A at least once, so the row cache is fresh and
        # the write-core's guards can pass.
        ok = wait_for(lambda: wall.comfort_reads >= 1, 90,
                      "component 400A comfort poll")
        check(ok, "component polls 400A and caches the golden row")
        if not ok:
            print(log.dump_tail())
            return 1
        time.sleep(1.0)  # let the reply land in the cache

        # 7. Trigger the steering pair write (heat 74 / cool 77 —
        # a fixed legal transport fixture).
        expected_pair = bytearray(COMFORT_ROW)
        expected_pair[28] = 74
        expected_pair[29] = 77
        golden_pair = build_frame(ADDR_TSTAT, 0x01, ADDR_SAM, 0x01, FUNC_WRITE,
                                  bytes([0x00, 0x40, 0x0A]) + bytes(expected_pair))
        with open(PAIR_TRIGGER, "w") as f:
            f.write("74 77\n")

        ok = wait_for(lambda: any(w.reg == 0x400A for w in wall.writes), 30,
                      "400A write frame on the bus")
        check(ok, "steering pair write emits a 400A write frame")
        pair_writes = [w for w in wall.writes if w.reg == 0x400A]
        if pair_writes:
            check(all(w.raw == golden_pair for w in pair_writes),
                  "400A write frame is byte-identical to golden "
                  "(full-row RMW, only bytes 28/29 changed, CRC valid)")
            check(all(w.payload[3 + 28] == 74 and w.payload[3 + 29] == 77
                      for w in pair_writes),
                  "written manual pair is heat 74 / cool 77")

        # 8. The wall now serves the adopted pair; the component
        # must verify it against the next 400A reply.
        ok = wait_for(lambda: log.has("400A write verified: thermostat "
                                      "serves the queued row"), 100,
                      "'400A write verified' log line")
        check(ok, "component verifies the pair against the next 400A reply")
        check(not log.has("400A write VERIFY MISMATCH"),
              "no 400A VERIFY MISMATCH logged")
        check(not log.has("400A write refused"),
              "no guard refused the pair write")
        with wall.lock:
            adopted = bytes(wall.comfort_row)
        check(adopted[28] == 74 and adopted[29] == 77,
              "emulated wall serves back heat 74 / cool 77")

        # 9. Furnace operating state: the wall has played the
        # idle furnace script since startup (0305 steady idle,
        # 0306 idle, 0316 stage 0). The hub's 5 s log line must
        # read burner=0 stage=0 rpm=0.
        ok = wait_for(lambda: log.has(FURNACE_EXPECTED["idle"]), 40,
                      "'FURNACE STATE burner=0 stage=0 rpm=0' (idle)")
        check(ok, "idle furnace: burner=0 stage=0 rpm=0")

        # Switch to the burning script and expect burner=1,
        # stage=2, rpm=1304 — the stage-2 heat call.
        with open(FURNACE_TRIGGER, "w") as f:
            f.write("burning\n")
        ok = wait_for(
            lambda: (log.last_matching("FURNACE STATE") or "").find(
                FURNACE_EXPECTED["burning"]) >= 0, 40,
            "'FURNACE STATE burner=1 stage=2 rpm=1304' (burning)")
        check(ok, "burning furnace: burner=1 stage=2 rpm=1304")
        check(log.last_matching("FURNACE STATE") is not None and
              FURNACE_EXPECTED["burning"] in log.last_matching("FURNACE STATE"),
              "latest FURNACE STATE line is the burning one")

        # Switch to the commissioning script: the furnace serves
        # the 02 A8 word with a 0x00 demand marker (the power-up
        # default). The demand gate must keep the burner OFF —
        # the newest log line, not just any line, must read
        # burner=0, because the idle phase already logged the
        # same values.
        before = log.count("FURNACE STATE")
        with open(FURNACE_TRIGGER, "w") as f:
            f.write("commissioning\n")
        ok = wait_for(
            lambda: (log.count("FURNACE STATE") > before and
                     (log.last_matching("FURNACE STATE") or "").find(
                         FURNACE_EXPECTED["commissioning"]) >= 0), 40,
            "new 'FURNACE STATE burner=0 stage=0 rpm=0' "
            "(commissioning)")
        check(ok, "commissioning word suppressed: burner=0 stage=0 rpm=0")
        with wall.lock:
            served = FURNACE_PHASES[wall.furnace_phase]
        check(served[1][5] == 0x02 and served[1][6] == 0xA8,
              "wall was serving the 02 A8 word during commissioning")

        # 10. R2 read-back repeat: refuse 400A writes, then issue
        # a fresh pair write (75/78 — the wall still serves the
        # scenario-2 pair 74/77, so the write must go out).
        with open(ADOPT_TRIGGER, "w") as f:
            f.write("off\n")
        time.sleep(1.0)  # let the wall pick the trigger up
        expected_r2 = bytearray(COMFORT_ROW)
        expected_r2[28] = 75
        expected_r2[29] = 78
        golden_r2 = build_frame(ADDR_TSTAT, 0x01, ADDR_SAM, 0x01, FUNC_WRITE,
                                bytes([0x00, 0x40, 0x0A]) + bytes(expected_r2))
        with wall.lock:
            r2_base = len([w for w in wall.writes if w.reg == 0x400A])
        log_mark = len(log.snapshot())  # R2 log slice starts here
        with open(PAIR_TRIGGER, "w") as f:
            f.write("75 78\n")

        ok = wait_for(lambda: len([w for w in wall.writes if w.reg == 0x400A]) > r2_base,
                      30, "R2 pair write frame on the bus")
        check(ok, "R2 pair write emits a 400A write frame")
        if not ok:
            print(log.dump_tail())
            return 1

        # Sent once: no second 400A frame may appear before the
        # first 400A reply proves the write did not land. The old
        # code sent two blind retransmits at +4 s / +8 s. The
        # proof is read off the component's own ordered log: the
        # repeat is queued only after the mismatch line is
        # emitted, so every "TX WRITE 400A" before that line is
        # a send the read-back did not trigger. The waits below
        # are scoped to the R2 log slice (log_mark): scenario 2
        # already logged a "400A write verified" line, and an
        # unscoped wait would match that stale line and check
        # the wall before the repeat has even landed.
        def r2_log_has(needle):
            return any(needle in ln for ln in log.snapshot()[log_mark:])
        ok = wait_for(lambda: r2_log_has("400A write VERIFY MISMATCH"), 120,
                      "'400A write VERIFY MISMATCH' log line")
        check(ok, "refused write logs VERIFY MISMATCH on the next 400A reply")
        r2_lines = log.snapshot()[log_mark:]
        mismatch_at = next((i for i, ln in enumerate(r2_lines)
                            if "400A write VERIFY MISMATCH" in ln), None)
        if mismatch_at is None:
            check(False, "mismatch log line present in the R2 log slice")
        else:
            tx_before = sum(1 for ln in r2_lines[:mismatch_at] if "TX WRITE 400A" in ln)
            check(tx_before == 1,
                  "write was sent exactly once before the mismatch "
                  f"(saw {tx_before} TX WRITE 400A lines, no blind retransmit)")
        def r2_frames():
            with wall.lock:
                return [w for w in wall.writes if w.reg == 0x400A][r2_base:]
        if r2_frames():
            check(all(w.raw == golden_r2 for w in r2_frames()),
                  "R2 write frame is byte-identical to golden "
                  "(full-row RMW, only bytes 28/29 changed)")

        # Repeated only on mismatch: a repeat frame must appear
        # after the mismatch log.
        ok = wait_for(lambda: len(r2_frames()) >= 2, 60,
                      "400A repeat frame after VERIFY MISMATCH")
        check(ok, "component repeats the write after VERIFY MISMATCH")
        if len(r2_frames()) >= 2:
            check(all(w.raw == golden_r2 for w in r2_frames()),
                  "repeat frame is byte-identical to golden")
        # Flip the wall back to adopting the moment a repeat is
        # seen: the repeat already on the wire was sent while the
        # wall refused, so it does not land — a later repeat (or
        # the throttled retry) is the one that must stick.
        with open(ADOPT_TRIGGER, "w") as f:
            f.write("on\n")

        # Never on verified read-back: once the wall serves the
        # pair, the component must verify and then stay silent.
        ok = wait_for(lambda: r2_log_has("400A write verified: thermostat "
                                         "serves the queued row"), 180,
                      "'400A write verified' log line after the repeat lands")
        check(ok, "component verifies the repeat against the next 400A reply")
        with wall.lock:
            adopted_r2 = bytes(wall.comfort_row)
        check(adopted_r2[28] == 75 and adopted_r2[29] == 78,
              "emulated wall serves back heat 75 / cool 78")
        n_after_verified = len(r2_frames())
        time.sleep(15)  # quiet window: a verified write is never repeated
        check(len(r2_frames()) == n_after_verified,
              "no further 400A write after verification "
              f"(saw {len(r2_frames()) - n_after_verified} more)")

        # The 4605 mode write from scenario 1 was also sent once.
        with wall.lock:
            mode_frames = [w for w in wall.writes if w.reg == 0x4605]
        check(len(mode_frames) == 1,
              "4605 mode write was sent exactly once (no blind repeats)")

        # 10b. C1 (build 60): a second write queued while the first
        # is pending must not cancel the first write's R2 repeat.
        # The wall refuses writes; write A (76/79) goes out once,
        # then write B (77/80) is issued within the same poll
        # interval — past the 10 s rate limit, before the next
        # 400A reply judges A. B must park in the deferred slot
        # (log line "verification deferred"), and A's repeat must
        # still appear after the mismatch. Then the wall adopts:
        # A's repeat lands and verifies, B's deferred verification
        # activates, B mismatches and repeats, and the wall ends
        # at 77/80.
        with open(ADOPT_TRIGGER, "w") as f:
            f.write("off\n")
        time.sleep(1.0)  # let the wall pick the trigger up
        expected_a = bytearray(COMFORT_ROW)
        expected_a[28] = 76
        expected_a[29] = 79
        golden_a = build_frame(ADDR_TSTAT, 0x01, ADDR_SAM, 0x01, FUNC_WRITE,
                               bytes([0x00, 0x40, 0x0A]) + bytes(expected_a))
        with wall.lock:
            c1_base = len([w for w in wall.writes if w.reg == 0x400A])
        log_mark_c1 = len(log.snapshot())
        with open(PAIR_TRIGGER, "w") as f:
            f.write("76 79\n")
        ok = wait_for(lambda: len([w for w in wall.writes if w.reg == 0x400A]) > c1_base,
                      30, "C1 write A frame on the bus")
        check(ok, "C1 write A emits a 400A write frame")
        if not ok:
            print(log.dump_tail())
            return 1
        # Past the 10 s rate limit, before the next 400A reply
        # judges A (the dedicated poll runs every 45 s).
        time.sleep(12)
        with open(PAIR_TRIGGER, "w") as f:
            f.write("77 80\n")
        ok = wait_for(lambda: len([w for w in wall.writes if w.reg == 0x400A]) > c1_base + 1,
                      30, "C1 write B frame on the bus")
        check(ok, "C1 write B emits a 400A write frame")
        if not ok:
            print(log.dump_tail())
            return 1

        def c1_log_has(needle):
            return any(needle in ln for ln in log.snapshot()[log_mark_c1:])
        # B must have parked in the deferred slot — if A had
        # already been judged, B would have armed directly and
        # this line would be absent (honest failure, not a pass).
        ok = wait_for(lambda: c1_log_has("verification deferred"), 20,
                      "'verification deferred' log line for write B")
        check(ok, "second write defers its verification while the first is pending")
        ok = wait_for(lambda: c1_log_has("400A write VERIFY MISMATCH"), 120,
                      "'400A write VERIFY MISMATCH' log line for write A")
        check(ok, "refused write A logs VERIFY MISMATCH on the next 400A reply")

        def c1_frames():
            with wall.lock:
                return [w for w in wall.writes if w.reg == 0x400A][c1_base:]
        # A's repeat must appear after the mismatch — B did not
        # cancel it. Count golden-A frames, not positions: if the
        # mismatch landed before B was triggered, the frames run
        # [A, repeat-A, B] instead of [A, B, repeat-A], and the
        # repeat is the second golden-A frame either way. The wait
        # is 120 s: a repeat requested within 45 s of the R2
        # stage's repeat is throttled and retried on the next poll.
        def c1_repeat_seen():
            return sum(1 for w in c1_frames() if w.raw == golden_a) >= 2
        ok = wait_for(c1_repeat_seen, 120,
                      "400A repeat frame for write A after VERIFY MISMATCH")
        check(ok, "component repeats write A after VERIFY MISMATCH (not cancelled by B)")
        # Flip the wall back to adopting the moment A's repeat is
        # seen: the repeat lands, A verifies, B's deferred
        # verification activates and B repeats in turn.
        with open(ADOPT_TRIGGER, "w") as f:
            f.write("on\n")
        ok = wait_for(lambda: sum(1 for ln in log.snapshot()[log_mark_c1:]
                                  if "400A write verified: thermostat serves the queued row" in ln) >= 2,
                      300, "both write A and write B verify")
        check(ok, "write A verifies, then deferred write B verifies after its repeat")
        with wall.lock:
            adopted_c1 = bytes(wall.comfort_row)
        check(adopted_c1[28] == 77 and adopted_c1[29] == 80,
              "emulated wall ends serving heat 77 / cool 80 (write B landed)")
        time.sleep(12)  # clear the comfort write rate limit for stage 11

        # 11. Issue 1 (PR #50): a reply must not verify a write
        # that is still queued, and a dropped write must not be
        # verified or resurrected. Flood the bus so the drain
        # cannot send (the bus never idles 50 ms) and arm a fresh
        # pair write (76/79) while flooded. The flood first serves
        # the current row (75/78) so the write arms as a real
        # write; once the queued log is seen, the flood switches
        # to serving the armed pair — without the fix the first
        # such reply "verifies" a write that never left the node.
        # The flood runs ~40 s, so the queued write is stale
        # (>30 s queue age) when the bus idles again: the drain
        # must drop it and disarm the verification, and the next
        # real poll reply (the wall still serves 75/78) must
        # neither verify it nor resurrect it with a repeat.
        with wall.lock:
            s5_base = len([w for w in wall.writes if w.reg == 0x400A])
            s5_reads = wall.comfort_reads
        log_mark5 = len(log.snapshot())
        with open(FLOOD_TRIGGER, "w") as f:
            f.write("75 78 60\n")
        time.sleep(2.0)  # let the flood start and the bus go busy
        with open(PAIR_TRIGGER, "w") as f:
            f.write("76 79\n")

        def s5_log_has(needle):
            return any(needle in ln for ln in log.snapshot()[log_mark5:])

        ok = wait_for(lambda: s5_log_has(
            "400A manual entry write queued (heat 76, cool 79, fan 0)"), 30,
            "scenario-5 pair write queued")
        check(ok, "flooded pair write arms (queued, not sent)")
        # Switch the flood to serving the armed pair: these replies
        # must not verify the still-queued write.
        with open(FLOOD_TRIGGER, "w") as f:
            f.write("76 79 40\n")
        time.sleep(5)  # flood replies keep serving the armed pair
        with wall.lock:
            s5_during = len([w for w in wall.writes if w.reg == 0x400A])
        check(s5_during == s5_base,
              "no 400A frame on the bus while flooded")
        check(not s5_log_has("400A write verified"),
              "flood replies do not verify the still-queued write")
        # Wait out the flood (40 s from the switch): the drain's
        # first attempt after the bus idles must drop the stale
        # write and disarm its verification.
        ok = wait_for(lambda: s5_log_has("400A verification disarmed"), 60,
                      "'400A verification disarmed' log line")
        check(ok, "dropped write disarms its verification")
        # The wall still serves 75/78: wait for the next real 400A
        # poll reply, then give any wrongful repeat time to appear.
        ok = wait_for(lambda: wall.comfort_reads > s5_reads, 120,
                      "next real 400A poll reply after the flood")
        check(ok, "component resumes polling 400A after the flood")
        time.sleep(10)
        check(not s5_log_has("400A write verified"),
              "no verification of the dropped write after the flood")
        check(not s5_log_has("400A write VERIFY MISMATCH"),
              "no mismatch (and no repeat) for the dropped write")
        with wall.lock:
            s5_after = len([w for w in wall.writes if w.reg == 0x400A])
        check(s5_after == s5_base,
              "no 400A frame after the flood (no resurrection)")
        # Diagnostic (scenario 5 only): how many flood frames the
        # wall actually emitted, so a failure can tell a broken
        # flood from a component that sent despite the flood.
        with wall.lock:
            s5_flood_n = wall.flood_emitted
            s5_flood_t0 = wall.flood_started_at
        print(f"[scenario-5] flood emitted {s5_flood_n} frames, "
              f"started {s5_flood_t0:.1f} (now {time.time():.1f})")

        # Hold an actual pre-write poll reply. Release it after the
        # write has reached the wall, before a post-write poll.
        with wall.lock:
            wall.hold_next_comfort_reply = True
            before_late = len([w for w in wall.writes if w.reg == 0x400A])
        log_mark_late = len(log.snapshot())
        if wait_for(lambda: wall.held_comfort_reply is not None, 65, "held pre-write 400A reply"):
            with open(PAIR_TRIGGER, "w") as f:
                f.write("73 78\n")
            sent = wait_for(lambda: len([w for w in wall.writes if w.reg == 0x400A]) > before_late,
                            4, "400A write while older poll is outstanding")
            check(sent, "write can reach the wall while an earlier read-back is outstanding")
            wall.reply(*wall.held_comfort_reply)
            check(wait_for(lambda: any("400A write verified" in line
                                       for line in log.snapshot()[log_mark_late:]),
                           75, "verification from a poll sent after the write"),
                  "new poll verifies the actual setpoint write")
            check(not any("400A write VERIFY MISMATCH" in line
                          for line in log.snapshot()[log_mark_late:]),
                  "delayed pre-write reply does not trigger a repeat")
        else:
            check(False, "emulator captured the pre-write reply")

        # A newer row during a short queue delay must cancel the full-row
        # write even though the queue is well within its 30-second limit.
        with wall.lock:
            before_changed = len([w for w in wall.writes if w.reg == 0x400A])
        log_mark_changed = len(log.snapshot())
        with open(FLOOD_TRIGGER, "w") as f:
            f.write("73 78 12\n")
        time.sleep(1)
        with open(PAIR_TRIGGER, "w") as f:
            f.write("72 79\n")
        check(wait_for(lambda: any("400A manual entry write queued (heat 72, cool 79" in line
                                   for line in log.snapshot()[log_mark_changed:]),
                       8, "fresh write queued during short flood"),
              "setpoint write was queued before the wall edit")
        with wall.lock:
            wall.comfort_row[29] = 80
        with open(FLOOD_TRIGGER, "w") as f:
            f.write("73 80 5\n")
        check(wait_for(lambda: any("TX WRITE 400A dropped: wall row changed before TX" in line
                                   for line in log.snapshot()[log_mark_changed:]),
                       15, "new wall row invalidated queued snapshot"),
              "recent queued write is dropped after a newer wall edit")
        time.sleep(10)  # clear the normal comfort write rate limit
        check(len([w for w in wall.writes if w.reg == 0x400A]) == before_changed,
              "queued write never overwrites the wall's newer setpoint")

        # A short read-back with all three manual-entry bytes
        # still present cannot authorize a full-row retry.
        with wall.lock:
            previous_writes = len([w for w in wall.writes if w.reg == 0x400A])
            wall.adopt_comfort = False
            wall.short_comfort_after_write = True
        log_mark6 = len(log.snapshot())
        with open(PAIR_TRIGGER, "w") as f:
            f.write("74 78\n")

        def short_reply_refused():
            return any("400A write repeat REFUSED" in line and "row is not 35 bytes" in line
                       for line in log.snapshot()[log_mark6:])

        check(wait_for(short_reply_refused, 75, "400A short read-back rejected"),
              "short 400A reply disarms verification instead of repeating an old row")
        time.sleep(3)
        with wall.lock:
            new_writes = [w for w in wall.writes if w.reg == 0x400A][previous_writes:]
        check(len(new_writes) == 1 and new_writes[0].payload[31:33] == bytes([74, 78]),
              "short 400A reply leaves only the original setpoint write on the bus")

        # Final wall contract over the whole run.
        other = [w for w in wall.writes if w.reg not in (0x4605, 0x400A)]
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
    print("\nAll host scenario checks PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
