#pragma once
// ============================================================
// infinitesp_core.h — the PURE core of the InfinitESP fork:
// bus frame codec + CRC, the 400A comfort-row codec, the 4605
// SYSCTRL mode codec, the cache-freshness policy, the write
// guards, the nursery steering law (owner decision D12), and
// the fan circulation ownership state machine.
//
// No ESPHome, UART, or Home Assistant dependencies: this header
// compiles on any host with a C++17 compiler, which is what
// makes it unit-testable (see TESTING.md at the repo root and
// tests/ next to firmware/). The ESPHome component is a thin
// shell over these functions — every protocol/control decision
// that can be pure lives here, and the tests pin the behavior.
//
// Extracted behavior-identically from infinitesp.cpp and the
// thermostat.yaml steering lambda (2026-12-07, tests stage 1).
// ============================================================

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace infinitesp_core {

// Node firmware version, bumped per node PR (the node's
// counterpart of PANEL_FW_BUILD for the panel). Single source
// of truth: thermostat.yaml exposes it to Home Assistant as a
// text sensor and prints it in the boot log, so the build the
// live node runs is visible in HA. Pinned by
// tests/test_node_version.cpp.
inline constexpr int kNodeFwVersion = 35;

// ------------------------------------------------------------
// Frame codec (ABCD bus).
// Wire layout: [dst, dst_bus, src, src_bus, len, pid, ext,
// func, payload(len bytes), crc_lo, crc_hi]. The CRC is the
// Modbus CRC-16 (reflected polynomial 0xA001, initial value
// 0x0000), computed over header + payload and appended
// little-endian. This matches ESPHome's crc16(data, len,
// 0x0000, 0xA001) call in InfinitESPComponent::compute_crc_.
// ------------------------------------------------------------
constexpr size_t kFrameHeaderSize = 8;
constexpr size_t kFrameCrcSize = 2;
constexpr size_t kFrameMinSize = kFrameHeaderSize + kFrameCrcSize;  // 10

inline uint16_t bus_crc16(const uint8_t *data, size_t len) {
  uint16_t crc = 0x0000;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++)
      crc = (crc & 0x0001) ? (uint16_t) ((crc >> 1) ^ 0xA001) : (uint16_t) (crc >> 1);
  }
  return crc;
}

struct BusFrame {
  uint8_t dst{0};
  uint8_t dst_bus{0};
  uint8_t src{0};
  uint8_t src_bus{0};
  uint8_t length{0};  // payload length, as carried in header byte 4
  uint8_t pid{0};
  uint8_t ext{0};
  uint8_t func{0};
  std::vector<uint8_t> payload;
};

// Build a complete wire frame exactly as transmit_frame_ does:
// pid and ext are always 0x00 on transmit.
inline std::vector<uint8_t> build_frame(uint8_t dst, uint8_t dst_bus, uint8_t src, uint8_t src_bus,
                                        uint8_t func, const std::vector<uint8_t> &payload) {
  std::vector<uint8_t> frame;
  frame.reserve(kFrameHeaderSize + payload.size() + kFrameCrcSize);
  frame.push_back(dst);
  frame.push_back(dst_bus);
  frame.push_back(src);
  frame.push_back(src_bus);
  frame.push_back((uint8_t) payload.size());
  frame.push_back(0x00);  // pid
  frame.push_back(0x00);  // ext
  frame.push_back(func);
  frame.insert(frame.end(), payload.begin(), payload.end());
  uint16_t crc = bus_crc16(frame.data(), frame.size());
  frame.push_back((uint8_t) (crc & 0xFF));
  frame.push_back((uint8_t) ((crc >> 8) & 0xFF));
  return frame;
}

// CRC check over exactly frame_len bytes (the caller derives
// frame_len from the frame's own len byte, never from a buffer
// size — issue #56).
inline bool frame_crc_valid(const uint8_t *bytes, size_t frame_len) {
  if (bytes == nullptr || frame_len < kFrameMinSize)
    return false;
  uint16_t computed = bus_crc16(bytes, frame_len - kFrameCrcSize);
  uint16_t received = (uint16_t) (bytes[frame_len - 2] | (bytes[frame_len - 1] << 8));
  return computed == received;
}

// Split a wire frame into header fields + payload. The payload
// is bounded by frame_len (never by a surrounding buffer —
// issue #56). Returns false when frame_len cannot hold the
// header + CRC + the payload its len byte claims.
inline bool parse_frame(const uint8_t *bytes, size_t frame_len, BusFrame &out) {
  if (bytes == nullptr || frame_len < kFrameMinSize)
    return false;
  if (frame_len < kFrameHeaderSize + (size_t) bytes[4] + kFrameCrcSize)
    return false;
  out.dst = bytes[0];
  out.dst_bus = bytes[1];
  out.src = bytes[2];
  out.src_bus = bytes[3];
  out.length = bytes[4];
  out.pid = bytes[5];
  out.ext = bytes[6];
  out.func = bytes[7];
  out.payload.assign(bytes + kFrameHeaderSize, bytes + frame_len - kFrameCrcSize);
  return true;
}

// ------------------------------------------------------------
// Comfort row codec (table 0x400A + zone - 1).
// A row is 35 bytes: 5 activities x 7 bytes. Per activity r:
// heat at r*7+0, cool at r*7+1, fan at r*7+2 (bytes 3..6 of an
// entry are the wall's own data; the codec never touches them).
// Activities: 0 home, 1 away, 2 sleep, 3 wake, 4 manual — the
// manual slot offsets are therefore 28 (heat), 29 (cool),
// 30 (fan). Fan encoding: 0 auto, 1 low, 2 med, 3 high.
// Setpoint bytes are whole degrees Fahrenheit.
// ------------------------------------------------------------
constexpr size_t kComfortActivityCount = 5;
constexpr size_t kComfortEntrySize = 7;
constexpr size_t kComfortRowSize = kComfortActivityCount * kComfortEntrySize;  // 35
constexpr uint8_t kActivityHome = 0;
constexpr uint8_t kActivityAway = 1;
constexpr uint8_t kActivitySleep = 2;
constexpr uint8_t kActivityWake = 3;
constexpr uint8_t kActivityManual = 4;
constexpr uint8_t kFanAuto = 0;
constexpr uint8_t kFanLow = 1;
constexpr uint8_t kFanMed = 2;
constexpr uint8_t kFanHigh = 3;

inline bool comfort_row_usable(const std::vector<uint8_t> &row, uint8_t activity) {
  return activity < kComfortActivityCount && row.size() >= kComfortRowSize;
}

// Entry getters: -1 when the row/activity cannot be read.
inline int comfort_heat_f(const std::vector<uint8_t> &row, uint8_t activity) {
  if (!comfort_row_usable(row, activity))
    return -1;
  return row[activity * kComfortEntrySize + 0];
}
inline int comfort_cool_f(const std::vector<uint8_t> &row, uint8_t activity) {
  if (!comfort_row_usable(row, activity))
    return -1;
  return row[activity * kComfortEntrySize + 1];
}
inline int comfort_fan(const std::vector<uint8_t> &row, uint8_t activity) {
  if (!comfort_row_usable(row, activity))
    return -1;
  return row[activity * kComfortEntrySize + 2];
}

struct ComfortApplyResult {
  bool changed{false};       // any provided byte actually moved
  bool pair_changed{false};  // the heat or cool byte moved (deadband applies)
};

// Apply the provided bytes of one activity to a row copy, in the
// write-core's exact semantics: a negative argument leaves that
// byte unchanged, and a byte already holding the requested value
// does not count as changed. Range checks are the caller's job
// (the write-core refuses out-of-range values before applying).
inline ComfortApplyResult comfort_apply(std::vector<uint8_t> &row, uint8_t activity, int heat_f,
                                        int cool_f, int fan_mode) {
  ComfortApplyResult result;
  if (!comfort_row_usable(row, activity))
    return result;
  size_t base = (size_t) activity * kComfortEntrySize;
  if (heat_f >= 0 && row[base + 0] != (uint8_t) heat_f) {
    row[base + 0] = (uint8_t) heat_f;
    result.changed = true;
    result.pair_changed = true;
  }
  if (cool_f >= 0 && row[base + 1] != (uint8_t) cool_f) {
    row[base + 1] = (uint8_t) cool_f;
    result.changed = true;
    result.pair_changed = true;
  }
  if (fan_mode >= 0 && row[base + 2] != (uint8_t) fan_mode) {
    row[base + 2] = (uint8_t) fan_mode;
    result.changed = true;
  }
  return result;
}

// The pair deadband the wall requires on any pair a write
// creates: cool >= heat + 3 °F.
inline bool comfort_pair_ok(int heat_f, int cool_f) { return cool_f - heat_f >= 3; }

// ------------------------------------------------------------
// SYSCTRL mode codec (table 0x4605, byte 8 = field 0x14).
// Encoding proven live 2026-12-01: 0 auto, 1 heat, 2 cool,
// 3 off, 4 fan only. The full row is 35 bytes; only byte 8 is
// the mode, the rest of the row is live data that a writer
// preserves byte-for-byte (full-row read-modify-write).
// ------------------------------------------------------------
constexpr size_t kSysctrlModeOffset = 8;
constexpr uint8_t kModeAuto = 0;
constexpr uint8_t kModeHeat = 1;
constexpr uint8_t kModeCool = 2;
constexpr uint8_t kModeOff = 3;
constexpr uint8_t kModeFanOnly = 4;

// -1 when the row is too short to hold the mode byte.
inline int sysctrl_mode(const std::vector<uint8_t> &row) {
  if (row.size() <= kSysctrlModeOffset)
    return -1;
  return row[kSysctrlModeOffset];
}

// Set byte 8 on a row copy; every other byte is preserved.
// Returns false when the row is too short.
inline bool sysctrl_with_mode(std::vector<uint8_t> &row, uint8_t mode) {
  if (row.size() <= kSysctrlModeOffset)
    return false;
  row[kSysctrlModeOffset] = mode;
  return true;
}

// Mapping to the emulator's set_mode encoding: the emulator
// numbers 3 = fan only and 4 = off — exactly swapped versus
// the 4605 wire encoding. Feeding a raw 4605 byte into
// set_mode (or vice versa) without this table swaps off and
// fan-only. The mapping is an involution: one table both ways.
// Values outside 0..4 pass through unchanged.
inline uint8_t sysctrl_mode_to_emulator(uint8_t mode) {
  if (mode == kModeOff)
    return 4;
  if (mode == kModeFanOnly)
    return 3;
  return mode;
}
inline uint8_t emulator_mode_to_sysctrl(uint8_t mode) { return sysctrl_mode_to_emulator(mode); }

// ------------------------------------------------------------
// Furnace operating state (IDU tables 0306 / 0316 / 0305).
// What the wall can show about the furnace itself — which heat
// stage it runs, whether gas is actually burning, and how fast
// the blower turns — as pure decoders over the captured rows.
// Proven from the live bus, 2026-12-13 (three independent heat
// calls: coldstart segment 06 heat 75-79 F, phase3-validation3
// 2026-11-03, 400a-test-20261030-141705; plus fan-only, cool,
// idle and rundown as negatives). Pinned by
// tests/test_furnace_state.cpp.
//
// 0316 (furnace config/status reply, 14 B, ~11 s poll):
//   [0] heat stage the furnace reports (low nibble): 0 off,
//     1 low, 2 high. It tracks the thermostat's 0305 demand
//     byte [0] within one poll (observed 0-4 s) — it is the
//     stage the furnace has accepted and is executing, NOT
//     proof the burner is lit: it already reads 1/2 during the
//     ~43-83 s ignition window while the burner is still off,
//     and reads 1 while the blower is stopped and CFM is 0.
//   [2] cooling flag (low bits 0x02 while cooling).
//   [4..5] airflow CFM, BE16; [7..8] duct static pressure,
//     BE16 / 65536 -> inH2O. (Decoded upstream; repeated here
//     only so the stage/burner story names its sources.)
// 0306 (furnace status reply, 10 B, ~3 s poll):
//   [1..2] blower RPM, BE16; [3..4] airflow CFM echo, BE16.
//   [5..6] the heat-active word: 02 A8 while the furnace is in
//     its heat-burning state, 00 C8 otherwise. Corpus-wide it
//     takes exactly these two values (453 x 02 A8, ~2570 x
//     00 C8 over every trace file). In all three heat calls it
//     flips 00 -> 02 at ignition — 61-83 s after the stage
//     demand, at the same poll the furnace's own CFM jumps to
//     heat airflow and ~3 s before the blower spins up — and
//     back 2-4 s after the demand drops, while the blower
//     keeps running its 2-minute rundown. It never reads 02 in
//     fan-only, cool (even at 1760 CFM), idle, or rundown.
//     The last byte [9] is NOT the flame signal: it reads 0x18
//     in cool at high CFM too (0x08 blower running, 0x10 high
//     speed/CFM, 0x04/0x02 transients) — it tracks the blower,
//     not the gas.
//   The word's exact physical meaning inside the furnace board
//     (gas valve open vs flame proven vs heat-exchanger state)
//     is NOT proven — no Ion firmware decode of 0306[5..6] and
//     no service-manual statement was found. What is proven is
//     the observable: 02 A8 ⟺ the furnace is in its burning
//     state in steady operation. The sensor is therefore named
//     for the observable ("Burner Active"), not for a mechanism.
// 0305 (thermostat demand write, 12 B, ~10 s burst):
//   [0] heat stage demand, [2] cool stage demand,
//   [4..5] blower CFM command, [11] = 0x78 in steady state,
//   0x00 in SystemInit/commissioning writes (verified on all
//   677 deduplicated writes in the corpus).
// The demand gate: after a system power-up or a thermostat
// recommissioning the furnace reports 02 A8 for minutes with
// NO burner (no demand, blower still) — the power-up default
// of the word — until the thermostat's first steady-state
// command, ~7-8 s after the first 0305 with [11] = 0x78. While
// [11] is 0x00, or no 0305 has been captured yet, the word
// cannot be trusted, so the burner answer is 0 (not burning)
// in the first case and unknown in the second — never 1.
// ------------------------------------------------------------
constexpr size_t kIduStatusSize = 10;    // furnace 0306 reply
constexpr size_t kIduConfigSize = 14;    // furnace 0316 reply
constexpr size_t kIduDemandSize = 12;    // thermostat 0305 write
constexpr uint8_t kIduDemandSteadyMarker = 0x78;  // 0305[11] in steady state

// Heat stage the furnace reports (0316 byte 0, low nibble):
// 0 off, 1 low, 2 high. Values above 2 pass through (the stock
// sensor allows 3 = high on other families). -1 when the row is
// missing or empty.
inline int idu_heat_stage(const std::vector<uint8_t> &config0316) {
  if (config0316.empty())
    return -1;
  return config0316[0] & 0x0F;
}

// Blower RPM and airflow CFM the furnace reports already have
// hub decoders (infinitesp.h: idu_blower_rpm_ over 0306 [1..2],
// idu_airflow_cfm_ over 0316 [4..5]) and HA sensors — this
// section adds only the two decoders that did not exist: the
// heat stage and the burner state.

// Burner (gas heat) active: -1 unknown, 0 off, 1 burning.
//   status0306: the furnace 0306 reply (10 B).
//   demand0305: the thermostat 0305 write (12 B), or nullptr
//     when no demand write has been captured yet.
// The demand gate (see the section comment) is load-bearing:
// without it the power-up default 02 A8 would read as a burner
// that is not lit. A missing/short status row is unknown, never
// a silent off — the hub's freshness gate turns a dead bus
// into unknown the same way.
inline int idu_burner_active(const std::vector<uint8_t> &status0306,
                             const std::vector<uint8_t> *demand0305) {
  if (status0306.size() < 7)
    return -1;
  if (demand0305 == nullptr || demand0305->size() < kIduDemandSize)
    return -1;
  if ((*demand0305)[11] != kIduDemandSteadyMarker)
    return 0;
  return (status0306[5] == 0x02 && status0306[6] == 0xA8) ? 1 : 0;
}

// ------------------------------------------------------------
// Cache freshness policy.
// Freshness is proof the WALL holds the cached bytes, so only a
// store of data that arrived in a real bus frame may stamp the
// row. A write-through store (from_response == false) updates
// the data — the next read-modify-write builds on what we
// wrote — but never the stamp: this dialect has no write ACK,
// so if replies for the register have died, the write gates
// must let the cache go stale on schedule instead of writing
// from an aging row forever.
// ------------------------------------------------------------
inline bool cache_stamp_on_store(bool from_response) { return from_response; }

// Fresh = a stamp exists and its age is within the ceiling.
// Millisecond subtraction is unsigned-wraparound safe, as in
// the component's register_fresh_.
inline bool cache_is_fresh(bool has_stamp, uint32_t now_ms, uint32_t stamp_ms,
                           uint32_t max_age_ms) {
  if (!has_stamp)
    return false;
  return (uint32_t) (now_ms - stamp_ms) <= max_age_ms;
}

// ------------------------------------------------------------
// Write guards (pure decisions; the component supplies the
// ages/intervals and owns the logging and the side effects).
// ------------------------------------------------------------
// Bus health: the thermostat has answered one of our polls
// within the ceiling. UINT32_MAX is the never-answered age.
inline bool bus_healthy(uint32_t reply_age_ms, uint32_t max_age_ms) {
  return reply_age_ms != UINT32_MAX && reply_age_ms <= max_age_ms;
}

// Rate limit: at most one write per min_interval; a zero last
// stamp means no write has happened yet this boot.
inline bool rate_limit_ok(uint32_t last_write_ms, uint32_t now_ms, uint32_t min_interval_ms) {
  if (last_write_ms == 0)
    return true;
  return (uint32_t) (now_ms - last_write_ms) >= min_interval_ms;
}

// ------------------------------------------------------------
// Nursery steering law (owner decision D12, 2026-12-01).
// One target; the wall's row stores a pair, so the unused byte
// is parked at the minimum legal separation and never pursued.
// State: 0 idle, 1 heat call, 2 cool call. All temperatures are
// degrees Fahrenheit; the target is rounded to whole degrees
// (lroundf) for the pair, thresholds compare against the raw
// float target.
//
// The hysteresis thresholds are symmetric offsets from the
// target, shared by heat and cool (mirrored), and adjustable
// from Home Assistant (owner, 2026-12-12):
//   start heat: sensor <= target - on_off   stop heat: sensor >= target - off_off
//   start cool: sensor >= target + on_off   stop cool: sensor <= target + off_off
// (The stop thresholds sit inside the target because the
// equipment's own tail carries the room the rest of the way.)
// Defaults on_off 0.7 / off_off 0.3 are the original law.
// The on offset must stay strictly above the off offset: an
// inverted pair (on <= off) would chatter the furnace, so an
// insane pair is never applied — it falls back to the
// defaults (see steer_sanitize_thresholds).
// ------------------------------------------------------------
constexpr int kSteerIdle = 0;
constexpr int kSteerHeat = 1;
constexpr int kSteerCool = 2;
constexpr float kSteerOnOffsetDefault = 0.7f;
constexpr float kSteerOffOffsetDefault = 0.3f;
constexpr float kSteerOnOffsetMin = 0.1f;
constexpr float kSteerOnOffsetMax = 1.5f;
constexpr float kSteerOffOffsetMin = 0.1f;
constexpr float kSteerOffOffsetMax = 1.0f;

struct SteerThresholds {
  float on_off{kSteerOnOffsetDefault};
  float off_off{kSteerOffOffsetDefault};
};

// Sane = both offsets inside their HA ranges and the on offset
// strictly above the off offset (the hysteresis must stay open).
inline bool steer_thresholds_sane(float on_off, float off_off) {
  return on_off >= kSteerOnOffsetMin && on_off <= kSteerOnOffsetMax &&
         off_off >= kSteerOffOffsetMin && off_off <= kSteerOffOffsetMax && on_off > off_off;
}

// Never apply an insane pair: fall back to the original law's
// thresholds instead of inverting the hysteresis.
inline SteerThresholds steer_sanitize_thresholds(float on_off, float off_off) {
  if (steer_thresholds_sane(on_off, off_off))
    return {on_off, off_off};
  return {kSteerOnOffsetDefault, kSteerOffOffsetDefault};
}

// Next call state. Adoption runs first: a call the equipment is
// already running is adopted so the same stop thresholds govern
// it — compressor running adopts a cool call (sensor still on
// the calling side of the stop threshold); a turning blower
// with the stored heat byte above its park adopts a heat call.
// The stored-byte condition keeps the furnace's blower tail
// from re-adopting a call this law just stopped.
//   compressor: -1 unknown, 0 off, 1 running
//   blower_rpm: -1 unknown, otherwise >= 0
//   stored_heat_f: the manual row's stored heat byte
// The threshold parameters are sanitized (insane pairs fall
// back to the 0.7 / 0.3 defaults); the no-threshold overload
// below is exactly the original law.
inline int steer_next_state(int state, float sensor_f, float target_f, int compressor,
                            int blower_rpm, int stored_heat_f, float on_off, float off_off) {
  SteerThresholds th = steer_sanitize_thresholds(on_off, off_off);
  int t_i = (int) lroundf(target_f);
  if (compressor == 1 && state != kSteerCool && sensor_f > target_f + th.off_off)
    state = kSteerCool;
  else if (compressor == 0 && blower_rpm > 0 && state == kSteerIdle &&
           sensor_f < target_f - th.off_off && stored_heat_f > t_i - 2)
    state = kSteerHeat;
  if (state == kSteerHeat && sensor_f >= target_f - th.off_off)
    state = kSteerIdle;
  else if (state == kSteerCool && sensor_f <= target_f + th.off_off)
    state = kSteerIdle;
  else if (state == kSteerIdle && sensor_f <= target_f - th.on_off)
    state = kSteerHeat;
  else if (state == kSteerIdle && sensor_f >= target_f + th.on_off)
    state = kSteerCool;
  return state;
}

inline int steer_next_state(int state, float sensor_f, float target_f, int compressor,
                            int blower_rpm, int stored_heat_f) {
  return steer_next_state(state, sensor_f, target_f, compressor, blower_rpm, stored_heat_f,
                          kSteerOnOffsetDefault, kSteerOffOffsetDefault);
}

// The pair as a pure function of (state, target):
//   heat call: heat = target + 1, cool = target + 4
//   cool call: heat = target - 4, cool = target - 1
//   idle:      heat = target - 2, cool = target + 2
// Clamps keep the pair writable at the edges: heat below 50
// pins heat to 50 and cool to heat + 3; cool above 99 pins cool
// to 99 and heat to cool - 3 (applied in this order).
inline std::pair<int, int> steer_pair(int state, float target_f) {
  int t_i = (int) lroundf(target_f);
  int ph, pc;
  if (state == kSteerHeat) {
    ph = t_i + 1;
    pc = t_i + 4;
  } else if (state == kSteerCool) {
    ph = t_i - 4;
    pc = t_i - 1;
  } else {
    ph = t_i - 2;
    pc = t_i + 2;
  }
  if (ph < 50) {
    ph = 50;
    pc = ph + 3;
  }
  if (pc > 99) {
    pc = 99;
    ph = pc - 3;
  }
  return {ph, pc};
}

// What the nursery switch-off reset writes (owner, 2026-12-10).
// The heat/cool pair with its 3 F gap is an AUTO-mode concept:
// in Heat mode only heat matters and cool may sit anywhere
// (even equal to heat); in Cool mode only cool matters. So the
// reset is mode-aware, using the polled 4605 system mode:
//   Heat: heat := target, cool untouched
//   Cool: cool := target, heat untouched
//   Auto / Off / Fan Only / unknown: heat := target,
//     cool := target + 3 (no active side to privilege, so the
//     pair lands with its gap; unknown/stale mode falls back
//     to the same pair — the caller maps stale to -1)
// Before this, switch-off wrote nothing and the house heated to
// whatever heat byte tracking had last left standing (target 72,
// heat at 74 -> house heated to 74; the mirror image over-cools
// in summer). A false write_* flag means "do not touch that
// byte"; the value beside it is then meaningless (-1).
struct SteerOffReset {
  bool write_heat;
  int heat_f;
  bool write_cool;
  int cool_f;
};

inline SteerOffReset steer_off_reset(int mode, float target_f) {
  int t = (int) lroundf(target_f);
  if (t < 50)
    t = 50;
  if (t > 99)
    t = 99;
  if (mode == kModeHeat)
    return {true, t, false, -1};
  if (mode == kModeCool)
    return {false, -1, true, t};
  int pc = t + 3;
  if (pc > 99) {
    pc = 99;
    t = pc - 3;
  }
  return {true, t, true, pc};
}

// ------------------------------------------------------------
// Fan circulation ownership (the write side of the fan-circ
// automation in thermostat.yaml). Circulation puts fan LOW on
// the manual slot's fan byte to top up the hour's blower
// minutes; ownership is the promise that WE put the LOW there
// and WE owe the wall its restore to AUTO. The byte itself
// cannot say whose LOW it is, so the ownership flag is the
// only thing standing between a finished circulation window
// and a fan that runs forever: it may be dropped ONLY when
// the restore write was accepted or the byte no longer holds
// our LOW.
//
// The machine runs in two phases per tick. Decision phase
// (pending == kNone): pick the next action from the inputs.
// Settlement phase (pending == the write a previous step this
// same tick asked for): fold the write's outcome back in — an
// accepted start claims ownership, an accepted stop releases
// it, and a REFUSED stop keeps ownership so the next tick
// retries the restore. (The 2026-12-07 review bug: the yaml
// used to clear ownership unconditionally after issuing the
// stop write, so a guard refusal — rate limit, stale cache,
// unhealthy bus — stranded the wall on LOW forever.)
// ------------------------------------------------------------
enum class CircAction : int {
  kNone = 0,     // do nothing this step
  kWriteLow,     // write fan LOW to the manual slot (start)
  kWriteAuto,    // write fan AUTO to the manual slot (stop)
  kClaim,        // take ownership: our LOW is on the byte
  kRelease,      // drop ownership: the byte is no longer ours
};

struct CircDecision {
  CircAction action{CircAction::kNone};
  // Settlement only: the stop write was refused by a hub
  // guard. Ownership is kept (action kNone) and the stop is
  // retried on the next tick; the adapter logs the retry.
  bool stop_refused{false};
};

// One step of the circulation state machine.
//   window_active: the circulation window is open — the
//     automation gates are on AND the hour's minute budget is
//     not yet met. The adapter folds its credit/ran minute
//     accounting into this one boolean; the accounting itself
//     stays in the adapter.
//   fan_byte: the manual slot's current fan byte (kFanAuto ..
//     kFanHigh); a negative value means the row is not cached
//     yet and no decision is possible.
//   owned: we own the byte (we put the LOW there). The flag is
//     persisted across reboots by the adapter, so a restored
//     true lands here exactly like a live one.
//   call_active: a real call drives the blower this minute.
//     The detection is asymmetric and the adapter computes it:
//     while owned, only the compressor proves a call (the
//     blower turns on OUR Low); while not owned, a turning
//     blower on an AUTO byte proves one too.
//   pending / write_result: settlement inputs — the write
//     action a previous step this same tick asked for
//     (kNone on the first step of a tick) and its outcome
//     (< 0 none reported, 0 refused by a hub guard,
//     > 0 accepted).
inline CircDecision circ_step(bool window_active, int fan_byte, bool owned, bool call_active,
                              CircAction pending, int write_result) {
  // Settlement phase: fold a write outcome back in.
  if (pending == CircAction::kWriteLow) {
    // Start: accepted — the LOW on the byte is ours. Refused —
    // no ownership; while the window stays open and the byte
    // stays AUTO, a later tick retries the start by itself.
    if (write_result > 0)
      return {CircAction::kClaim, false};
    return {CircAction::kNone, false};
  }
  if (pending == CircAction::kWriteAuto) {
    // Stop: accepted — the byte is restored, release. Refused —
    // the wall still runs our LOW: KEEP ownership and let the
    // next tick retry the restore. Releasing here is the bug
    // this machine exists to prevent.
    if (write_result > 0)
      return {CircAction::kRelease, false};
    return {CircAction::kNone, true};
  }
  // Decision phase.
  if (fan_byte < 0)
    return {CircAction::kNone, false};
  if (owned) {
    // A call owns the blower, not us: keep ownership and wait
    // it out (the adapter credits the call minute).
    if (call_active)
      return {CircAction::kNone, false};
    // Window still open: keep circulating.
    if (window_active)
      return {CircAction::kNone, false};
    // Stop: restore AUTO while our LOW is still on the byte.
    // If the byte already moved off LOW there is nothing to
    // write — ownership simply ends.
    if (fan_byte == kFanLow)
      return {CircAction::kWriteAuto, false};
    return {CircAction::kRelease, false};
  }
  // Not owned: a call or a closed window keeps us out entirely.
  if (call_active || !window_active)
    return {CircAction::kNone, false};
  // Start only from AUTO. The wall's own Low/Med/High on the
  // byte is never touched (a standing Low satisfies the window
  // by itself).
  if (fan_byte == kFanAuto)
    return {CircAction::kWriteLow, false};
  return {CircAction::kNone, false};
}

}  // namespace infinitesp_core
