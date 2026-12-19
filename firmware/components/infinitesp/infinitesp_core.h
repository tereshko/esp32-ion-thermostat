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

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace infinitesp_core {

// Node firmware version, bumped per node PR (the node's
// counterpart of PANEL_FW_BUILD for the panel). Single source
// of truth: thermostat.yaml exposes it to Home Assistant as a
// text sensor and prints it in the boot log, so the build the
// live node runs is visible in HA. Pinned by
// tests/test_node_version.cpp.
inline constexpr int kNodeFwVersion = 61;

// ------------------------------------------------------------
// Frame codec (ABCD bus).
// Wire layout: [dst, dst_bus, src, src_bus, len, pid, ext,
// func, payload(len bytes), crc_lo, crc_hi]. The CRC is the
// Modbus CRC-16 (reflected polynomial 0xA001, initial value
// 0x0000), computed over header + payload and appended
// little-endian. This matches ESPHome's crc16(data, len,
// 0x0000, 0xA001) call in infinitesp_core::bus_crc16.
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

// Exact layout only (N1): the wall zero-fills what a short write does not
// cover, and an over-long row is a different (unknown) layout that the
// full-row read-modify-write would send back whole.
inline bool comfort_row_usable(const std::vector<uint8_t> &row, uint8_t activity) {
  return activity < kComfortActivityCount && row.size() == kComfortRowSize;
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
constexpr size_t kSysctrlRowSize = 35;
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
// Returns false unless the row is exactly the 35-byte layout (N1): a
// short cached row would become a short write, which the wall
// zero-fills.
inline bool sysctrl_with_mode(std::vector<uint8_t> &row, uint8_t mode) {
  if (row.size() != kSysctrlRowSize)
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
// RMW base-row validation (R4 / registry C19).
// A full-row read-modify-write sends the cached row back to
// the wall byte-for-byte except for the byte(s) this write
// changes — so the cached row IS the write, and a corrupt base
// row would be written back whole. Upstream infinitesp #48: a
// CRC-valid "glued" frame can appear inside a 35-byte row —
// two frames' bytes concatenated in the RX buffer, the parser
// taking a wrong boundary, so the row holds the tail of one
// frame and the head of the next with runs of zeros where the
// parser skipped bytes. Length alone (F1's == 35) cannot catch
// that: a glued row is exactly 35 bytes long. So before any
// RMW write the cached row must pass three checks, in this
// order:
//   1. exact size (35);
//   2. no embedded valid frame: at some offset inside the row
//      a second frame header whose len byte fits inside the row
//      and whose Modbus CRC-16 over header + payload matches
//      the two bytes after it;
//   3. every structured byte in its plausible range: comfort
//      setpoints 40–99 °F (whole °F; on a Celsius bus the row
//      holds half-degrees °C, 9–74 — the same 40–99 °F window,
//      issue #49), fan 0–3; sysctrl mode byte 0–4.
// The scan runs before the range checks so the refusal names
// the mechanism (a glued frame's bytes are meaningless as
// setpoints) instead of the symptom. A row that fails is
// refused for RMW — the write is dropped, never attempted with
// a repaired row — exactly like the existing "row cache stale"
// refusal: the next poll refreshes the cache and the next
// write attempt re-validates.
// What this does NOT cover: a truncated glued frame (its CRC
// never arrives, so no scan can prove it), and the unstructured
// bytes of a row (comfort bytes 3–6 of each entry, most of the
// 4605 row) — those have no proven range to check against, so
// garbage there passes unless it happens to form a valid
// embedded frame. The 4605 dictionary ranges
// (WRITE-4605-SEMANTICS.md §2) are not enforced either: the
// field meanings behind them are unestablished, and a wrong
// range would refuse legitimate mode writes.
// ------------------------------------------------------------

// Plausible setpoint window, verified against the write-core's
// own guards (infinitesp.cpp: write_comfort_bytes_ refuses a
// requested heat/cool outside 40–99 °F): the cached row must
// hold nothing outside the window the wall itself accepts.
constexpr uint8_t kSetpointMinF = 40;
constexpr uint8_t kSetpointMaxF = 99;
// Same window on a Celsius bus, in the row's half-degree °C
// units: 40 °F = 4.4 °C -> 9; 99 °F = 37.2 °C -> 74.
constexpr uint8_t kSetpointMinCHalf = 9;
constexpr uint8_t kSetpointMaxCHalf = 74;

enum class RowValidation { kOk, kBadSize, kGluedFrame, kBadSetpoint, kBadFan, kBadMode, kBadDeadband };

inline const char *row_validation_reason(RowValidation v) {
  switch (v) {
    case RowValidation::kOk: return "ok";
    case RowValidation::kBadSize: return "row is not 35 bytes";
    case RowValidation::kGluedFrame: return "embedded valid frame inside the row (glued frame)";
    case RowValidation::kBadSetpoint: return "setpoint byte outside 40-99 F (9-74 half-degrees C)";
    case RowValidation::kBadFan: return "fan byte outside 0-3";
    case RowValidation::kBadMode: return "mode byte outside 0-4";
    case RowValidation::kBadDeadband: return "pair would break the 3 F deadband (need cool >= heat + 3)";
  }
  return "unknown";
}

// True when some offset inside the row starts a complete frame:
// the len byte at offset+4 fits the rest of the row, and the
// Modbus CRC-16 over header + payload matches the two bytes
// after it. A run of zeros is not a frame: a real frame's dst
// and src are bus addresses, never 0x00 — without that guard a
// 10-byte zero run (len 0, and the CRC of all-zero bytes is
// 0x0000) would read as a valid empty frame, and a genuine row
// can hold long zero runs in its unstructured bytes.
inline bool row_contains_embedded_frame(const std::vector<uint8_t> &row) {
  if (row.size() < kFrameMinSize)
    return false;
  for (size_t i = 0; i + kFrameMinSize <= row.size(); i++) {
    if (row[i] == 0 && row[i + 2] == 0)
      continue;
    size_t frame_len = kFrameHeaderSize + (size_t) row[i + 4] + kFrameCrcSize;
    if (i + frame_len > row.size())
      continue;
    if (frame_crc_valid(row.data() + i, frame_len))
      return true;
  }
  return false;
}

// Comfort row (400A family) as an RMW base. `celsius` selects
// the row's units: whole °F, or half-degrees °C on a Celsius
// bus. Every activity is checked, not just the one being
// written — the whole row goes back to the wall.
inline RowValidation comfort_row_valid_for_rmw(const std::vector<uint8_t> &row, bool celsius = false) {
  if (row.size() != kComfortRowSize)
    return RowValidation::kBadSize;
  if (row_contains_embedded_frame(row))
    return RowValidation::kGluedFrame;
  uint8_t lo = celsius ? kSetpointMinCHalf : kSetpointMinF;
  uint8_t hi = celsius ? kSetpointMaxCHalf : kSetpointMaxF;
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t base = (size_t) a * kComfortEntrySize;
    if (row[base + 0] < lo || row[base + 0] > hi || row[base + 1] < lo || row[base + 1] > hi)
      return RowValidation::kBadSetpoint;
    if (row[base + 2] > kFanHigh)
      return RowValidation::kBadFan;
  }
  return RowValidation::kOk;
}

// SYSCTRL row (4605) as an RMW base: only byte 8 has a proven
// range (the mode, 0–4, live 2026-12-01); the rest of the row
// is live wall data with no proven range, so the glued-frame
// scan is the only check that covers it.
inline RowValidation sysctrl_row_valid_for_rmw(const std::vector<uint8_t> &row) {
  if (row.size() != kSysctrlRowSize)
    return RowValidation::kBadSize;
  if (row_contains_embedded_frame(row))
    return RowValidation::kGluedFrame;
  if (row[kSysctrlModeOffset] > kModeFanOnly)
    return RowValidation::kBadMode;
  return RowValidation::kOk;
}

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
// 32-bit arguments keep the unsigned-wraparound subtraction. When
// either clock is 64-bit (Clock64, N6) the age is exact: a stamp
// one full millis() cycle (~49.7 days) old no longer looks young.
template <typename Now, typename Stamp>
inline bool cache_is_fresh(bool has_stamp, Now now_ms, Stamp stamp_ms, uint32_t max_age_ms) {
  if (!has_stamp)
    return false;
  if (sizeof(Now) > 4 || sizeof(Stamp) > 4) {
    const uint64_t n = (uint64_t) now_ms, s = (uint64_t) stamp_ms;
    return n >= s && (n - s) <= max_age_ms;
  }
  return (uint32_t) ((uint32_t) now_ms - (uint32_t) stamp_ms) <= max_age_ms;
}

// 32-bit millis() extended to a monotonic 64-bit clock. extend() must
// run at least once per wrap period (~49.7 days); loop() calls it
// every iteration.
struct Clock64 {
  uint32_t last{0};
  uint64_t high{0};
  uint64_t extend(uint32_t now32) {
    if (now32 < last)
      high += (uint64_t) 1 << 32;
    last = now32;
    return high | now32;
  }
};

// Age in ms for the 32-bit getters (UINT32_MAX is reserved for
// "never"): saturates one below it, and never goes negative.
inline uint32_t age_ms_sat(uint64_t now_ms, uint64_t stamp_ms) {
  if (stamp_ms >= now_ms)
    return 0;
  const uint64_t age = now_ms - stamp_ms;
  return age >= UINT32_MAX ? UINT32_MAX - 1 : (uint32_t) age;
}

// TX-time verdict for a queued guarded write (400A / 4605). The
// write-core checks its guards at enqueue, but the frame goes out
// later (bus-idle gate, install-discovery holdoff up to 180 s), so the
// row snapshot and the bus health it relied on can be stale by then
// (N2/N4). reply_age_ms: age of the thermostat's last reply to our
// poll, UINT32_MAX = never.
enum class WriteTxVerdict : uint8_t { kSend, kDropStale, kDropBusDown };

// Equal read-backs do not invalidate a queued full-row write. Any change,
// including a malformed replacement, invalidates the captured revision.
struct WriteRowBase {
  std::vector<uint8_t> row;
  uint32_t revision{};
  void observe(const std::vector<uint8_t> &observed) {
    if (row == observed) return;
    row = observed;
    ++revision;
  }
};

inline bool poll_after_write(uint32_t poll_tx, uint32_t write_tx) {
  const uint32_t distance = poll_tx - write_tx;
  return distance != 0 && distance < 0x80000000u;
}

inline int ble_sample_age_seconds(uint64_t now_ms, uint64_t sample_ms) {
  if (sample_ms > now_ms) return INT32_MAX;
  const uint64_t elapsed = (now_ms - sample_ms) / 1000;
  return elapsed > INT32_MAX ? INT32_MAX : static_cast<int>(elapsed);
}

// The heartbeat payload identifies a receipt. Only the node's
// monotonic clock measures its age. -1 leaves Dead-man unarmed.
inline int deadman_heartbeat_age_seconds(uint64_t now_ms, uint64_t received_ms) {
  if (received_ms == UINT64_MAX || received_ms > now_ms) return -1;
  return static_cast<int>(age_ms_sat(now_ms, received_ms) / 1000);
}

template<class BinarySensor>
void publish_burner_readback(BinarySensor &sensor, int value) {
  if (value >= 0) sensor.publish_state(value == 1);
  else if (sensor.has_state()) sensor.invalidate_state();
}
inline WriteTxVerdict write_tx_verdict(bool already_sent, uint64_t queued_age_ms,
                                       uint32_t reply_age_ms, uint32_t max_queue_age_ms,
                                       uint32_t bus_max_reply_age_ms) {
  if (!already_sent && queued_age_ms > max_queue_age_ms)
    return WriteTxVerdict::kDropStale;
  if (reply_age_ms == UINT32_MAX || reply_age_ms > bus_max_reply_age_ms)
    return WriteTxVerdict::kDropBusDown;
  return WriteTxVerdict::kSend;
}

// ------------------------------------------------------------
// Post-write read-back (R2, 2026-12-15). This dialect has no
// write ACK, so the next poll reply is the only proof a row
// write landed — and it is the ONLY trigger for a repeat.
// A queued 400A/4605 write is sent exactly once (no blind
// retransmits: a repeat that fires before the wall has even
// answered would re-assert bytes the wall may already hold,
// and on a lost frame it only triples the bus traffic). A
// repeat is queued only when the verifying reply does NOT
// contain the written bytes, at most once per 45 s per row.
// ------------------------------------------------------------
// Written-byte mask for one comfort entry: bit 0 heat, bit 1
// cool, bit 2 fan. Only the bytes the write actually changed
// are its proof: the rest of the entry (and the other
// activities) is live — the wall may legitimately move it
// (a manual setpoint edited at the wall, a profile change)
// — so a full-row comparison would cry mismatch on a write
// that landed and repeat a stale snapshot over the wall's own
// change. A short row on either side proves nothing, so it
// reads as a mismatch (the repeat path, not the verified one).
constexpr uint8_t kVerifyMaskHeat = 0x01;
constexpr uint8_t kVerifyMaskCool = 0x02;
constexpr uint8_t kVerifyMaskFan = 0x04;

// Mask of the entry bytes that differ between the row a write was
// built on and the row it produced: the bytes the write changed,
// which are the only bytes its read-back verification may judge.
// A short row on either side yields mask 0 (nothing provable).
inline uint8_t comfort_verify_mask(const std::vector<uint8_t> &old_row,
                                   const std::vector<uint8_t> &new_row, uint8_t activity) {
  size_t base = (size_t) activity * kComfortEntrySize;
  if (old_row.size() < base + 3 || new_row.size() < base + 3)
    return 0;
  uint8_t mask = 0;
  if (old_row[base + 0] != new_row[base + 0])
    mask |= kVerifyMaskHeat;
  if (old_row[base + 1] != new_row[base + 1])
    mask |= kVerifyMaskCool;
  if (old_row[base + 2] != new_row[base + 2])
    mask |= kVerifyMaskFan;
  return mask;
}

inline bool comfort_entry_matches(const std::vector<uint8_t> &served,
                                  const std::vector<uint8_t> &written, uint8_t activity,
                                  uint8_t mask) {
  size_t base = (size_t) activity * kComfortEntrySize;
  if (served.size() < base + 3 || written.size() < base + 3)
    return false;
  if ((mask & kVerifyMaskHeat) && served[base + 0] != written[base + 0])
    return false;
  if ((mask & kVerifyMaskCool) && served[base + 1] != written[base + 1])
    return false;
  if ((mask & kVerifyMaskFan) && served[base + 2] != written[base + 2])
    return false;
  return true;
}

// R2 repeat validation (PR #50, issue 2): the verify-repeat
// re-asserts the written bytes on top of the row the wall just
// served, and until this fix it bypassed the write-core's guard
// chain (write_comfort_bytes_) entirely — a single-byte write
// repeated onto a row whose other setpoint moved at the wall
// could create a pair the normal path would refuse (cool <
// heat + 3). A repeat must pass the same invariants the normal
// path enforces on the row it creates: the whole row must be a
// valid RMW base (R4), and the pair the repeat creates must keep
// the 3 F deadband — unless the mask does not touch the pair
// (a fan-only repeat re-asserts no setpoint, mirroring the
// normal path's pair_changed rule) or the original write was
// deadband-exempt (nursery switch-off reset in Heat/Cool, where
// the gap is an Auto-mode concept). The 4605 repeat has no pair
// and is validated with sysctrl_row_valid_for_rmw() at the call
// site. Returns kOk, or the failing check.
inline RowValidation verify_repeat_row_ok(const std::vector<uint8_t> &row, uint8_t activity,
                                          uint8_t mask, bool deadband_exempt) {
  RowValidation v = comfort_row_valid_for_rmw(row);
  if (v != RowValidation::kOk)
    return v;
  if (!deadband_exempt && (mask & (kVerifyMaskHeat | kVerifyMaskCool))) {
    size_t base = (size_t) activity * kComfortEntrySize;
    if (row.size() < base + 2)
      return RowValidation::kBadSize;
    if (!comfort_pair_ok(row[base + 0], row[base + 1]))
      return RowValidation::kBadDeadband;
  }
  return RowValidation::kOk;
}

inline RowValidation build_comfort_repeat(const std::vector<uint8_t> &served,
                                          const std::vector<uint8_t> &written, uint8_t activity,
                                          uint8_t mask, bool deadband_exempt,
                                          std::vector<uint8_t> &repeat) {
  auto result = comfort_row_valid_for_rmw(served);
  if (result != RowValidation::kOk) return result;
  if (written.size() != kComfortRowSize || activity >= kComfortActivityCount)
    return RowValidation::kBadSize;
  auto row = served;
  const size_t base = activity * kComfortEntrySize;
  if (mask & kVerifyMaskHeat) row[base] = written[base];
  if (mask & kVerifyMaskCool) row[base + 1] = written[base + 1];
  if (mask & kVerifyMaskFan) row[base + 2] = written[base + 2];
  result = verify_repeat_row_ok(row, activity, mask, deadband_exempt);
  if (result == RowValidation::kOk) repeat = std::move(row);
  return result;
}

inline RowValidation build_sysctrl_repeat(const std::vector<uint8_t> &served,
                                          const std::vector<uint8_t> &written,
                                          std::vector<uint8_t> &repeat) {
  auto result = sysctrl_row_valid_for_rmw(served);
  if (result != RowValidation::kOk) return result;
  if (written.size() != kSysctrlRowSize) return RowValidation::kBadSize;
  auto row = served;
  row[kSysctrlModeOffset] = written[kSysctrlModeOffset];
  result = sysctrl_row_valid_for_rmw(row);
  if (result == RowValidation::kOk) repeat = std::move(row);
  return result;
}

// Keep live telemetry separate from evidence for the current logical write.
class ComfortReadback {
 public:
  // Take a new token at enqueue. A repeat keeps the original token, while a
  // new writer cannot accidentally settle an older caller's request.
  void begin_write() {
    advance_generation_();
    request_ = generation_;
    confirmed_ = false;
  }

  void observe(const std::vector<uint8_t> &row, bool celsius = false, bool confirms_write = true) {
    if (comfort_row_valid_for_rmw(row, celsius) != RowValidation::kOk) return;
    for (size_t i = 0; i < bytes_.size(); ++i) bytes_[i] = row[i];
    has_bytes_ = true;
    if (!confirms_write) return;
    verified_bytes_ = bytes_;
    confirmed_ = true;
    advance_generation_();
  }

  uint32_t generation() const { return generation_; }
  int heat(uint8_t activity) const { return field(activity, 0); }
  int cool(uint8_t activity) const { return field(activity, 1); }
  int fan(uint8_t activity) const { return field(activity, 2); }
  bool fan_since(uint32_t since, uint8_t activity, uint8_t fan) const {
    return confirmed_since_(since, activity) && matches_(activity, 2, fan);
  }
  bool pair_since(uint32_t since, uint8_t activity, uint8_t heat_f, uint8_t cool_f) const {
    return confirmed_since_(since, activity) && matches_(activity, 0, heat_f) && matches_(activity, 1, cool_f);
  }

 private:
  void advance_generation_() {
    if (++generation_ == 0) ++generation_;  // reserve zero for no reply/request
  }

  bool confirmed_since_(uint32_t since, uint8_t activity) const {
    return confirmed_ && generation_ != since && activity < kComfortActivityCount &&
           (request_ == 0 || request_ == since);
  }

  bool matches_(uint8_t activity, size_t offset, uint8_t value) const {
    const size_t index = activity * kComfortEntrySize + offset;
    return verified_bytes_[index] == value && bytes_[index] == value;
  }

  int field(uint8_t activity, size_t offset) const {
    if (!has_bytes_ || activity >= kComfortActivityCount) return -1;
    return bytes_[activity * kComfortEntrySize + offset];
  }

  std::array<uint8_t, kComfortRowSize> bytes_{};
  std::array<uint8_t, kComfortRowSize> verified_bytes_{};
  uint32_t generation_{};
  uint32_t request_{};
  bool has_bytes_{false};
  bool confirmed_{false};
};

enum class DeadmanBaselineAction { kWait, kWrite, kSettled };
inline DeadmanBaselineAction deadman_baseline_action(bool requested, bool confirmed,
                                                       bool in_flight, int heat, int cool, int parked_heat, int parked_cool) {
  if (requested && confirmed) return DeadmanBaselineAction::kSettled;
  if (in_flight || heat < 0 || cool < 0 || (heat == parked_heat && cool == parked_cool))
    return DeadmanBaselineAction::kWait;
  return DeadmanBaselineAction::kWrite;
}

// 4605 verification compares byte 8 ONLY: the rest of the row
// is live (byte 21 flaps) and may legitimately differ from the
// row the write was built on. A short row on either side reads
// as a mismatch.
inline bool sysctrl_mode_matches(const std::vector<uint8_t> &served,
                                 const std::vector<uint8_t> &written) {
  if (served.size() <= kSysctrlModeOffset || written.size() <= kSysctrlModeOffset)
    return false;
  return served[kSysctrlModeOffset] == written[kSysctrlModeOffset];
}

// Repeat throttle: at most one repeat per min_interval_ms per
// row. last_repeat_ms == 0 means this row has never been
// repeated, so the first repeat is always due. Unsigned
// subtraction keeps the age correct across the millis() wrap.
inline bool verify_repeat_due(uint32_t now_ms, uint32_t last_repeat_ms, uint32_t min_interval_ms) {
  if (last_repeat_ms == 0)
    return true;
  return (uint32_t) (now_ms - last_repeat_ms) >= min_interval_ms;
}

// Whether the last completed verification may bless a write
// that is still awaiting its own read-back. Each arming gets a
// sequence number and each completion records the arming it
// judged: a stale OK — a previous write that verified, before
// a newer write was queued — must never count for the newer
// one (otherwise the dead-man would mark an outage handled,
// or circulation would claim a LOW, on a write the wall never
// served). Only done_seq == armed_seq with a match counts.
inline bool verify_currently_ok(bool last_ok, uint32_t armed_seq, uint32_t done_seq) {
  return last_ok && armed_seq != 0 && done_seq == armed_seq;
}

// Build 61 (path #3): consecutive 400A VERIFY MISMATCHes of the
// currently armed write that mean the wall is not adopting the
// pair (not in Touch-N-Go Manual, or re-seeding every write).
// After this many, the steering status stops saying "ok" and
// names the wall instead (kWallNotAdopting).
inline constexpr uint8_t kComfortVerifyMismatchStuckThreshold = 3;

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
// Nursery steering law (owner decision D12, 2026-12-01;
// absolute thresholds, owner 2026-12-18, build 56).
// Three numbers, all absolute degrees Fahrenheit, all set
// from Home Assistant: the target (Nursery Target), and the
// heat start/stop temperatures (Nursery Heat On / Heat Off).
// The wall's row stores a pair, so the unused byte is parked
// 4 F away (D, build 56: a constant, no longer a number) and
// never pursued. State: 0 idle, 1 heat call, 2 cool call.
// The target is rounded to whole degrees (lroundf) for the
// pair; thresholds compare against the raw float values.
//
//   start heat: sensor <= heat_on    stop heat: sensor >= heat_off
//   start cool: sensor >= cool_on    stop cool: sensor <= cool_off
//   cool_on  = target + (target - heat_on)   (mirrored around the target)
//   cool_off = target + (target - heat_off)
// Owner's example (target 72): heat starts at 71.4 and stops
// at 71.8; cool mirrors to 72.6 / 72.2.
//
// The triple must satisfy heat_on < heat_off <= target, all
// finite and inside the writable 40..99 band (the HA numbers
// enforce the narrower 60..80 / 50..90 ranges on top). A set
// that would break the triple is REJECTED in the yaml (the
// number keeps its previous value, the status says so); the
// core never applies an invalid triple either —
// steer_next_state returns the state unchanged. There is no
// fallback to defaults: a frozen law is diagnosable, a
// silently substituted threshold is not.
// ------------------------------------------------------------
constexpr int kSteerIdle = 0;
constexpr int kSteerHeat = 1;
constexpr int kSteerCool = 2;
// D, the parking distance of the unused pair byte (build 56:
// a constant 4, no longer an HA number).
constexpr float kSteerStopDrop = 4.0f;
// Fallback target for the switch-off reset when the target is
// NaN/inf (build 54 behaviour, restored in build 56).
constexpr float kSteerFallbackTargetF = 72.0f;

// Valid = finite, inside the writable band, and the hysteresis
// open: heat_on strictly below heat_off, heat_off at or below
// the target (so the mirrored cool thresholds stay open too).
inline bool steer_thresholds_valid(float target, float heat_on, float heat_off) {
  return std::isfinite(target) && std::isfinite(heat_on) && std::isfinite(heat_off) &&
         target >= 40 && target <= 99 && heat_on >= 40 && heat_on <= 99 &&
         heat_off >= 40 && heat_off <= 99 && heat_on < heat_off && heat_off <= target;
}

// Mirrored cool thresholds (see the header above).
inline float steer_cool_on_f(float target, float heat_on) {
  return target + (target - heat_on);
}
inline float steer_cool_off_f(float target, float heat_off) {
  return target + (target - heat_off);
}

// ------------------------------------------------------------
// Steering sensor-input validation (D12 + B7, owner 2026-12-15).
// The law only ever sees a nursery reading that passed this
// gate. A reading outside -10..50 C is DISCARDED as invalid:
// the law stays silent exactly as if there were no temperature
// at all — no pair writes, same as a stale or NaN reading.
// The bounds are inclusive: -10 and 50 are accepted,
// -10.1 / 50.1 are rejected. (B7's original recommendation
// was 5..40 C; the owner approved -10..50 C instead.) The
// 900 s staleness gate is unchanged.
// The reason is the value the thermostat.yaml steering lambda
// records for the R1 steering-status text sensor, so a discard
// is visible in HA as "BLE out of range" instead of silence.
// Precedence when several faults apply: NaN > unsynced clock
// > stale > out of range.
// ------------------------------------------------------------
constexpr float kBleTempMinC = -10.0f;
constexpr float kBleTempMaxC = 50.0f;
constexpr int kSteerSensorMaxAgeS = 900;
constexpr int kSteerClockMinEpoch = 1700000000;

// Plausibility only: NaN and anything outside -10..50 C fails.
// (Staleness and the clock are the validation function's job,
// not this predicate's.)
inline bool steer_sensor_plausible_c(float t_c) {
  return !std::isnan(t_c) && t_c >= kBleTempMinC && t_c <= kBleTempMaxC;
}

enum class SteerSensorReason : uint8_t {
  kOk = 0,             // reading usable
  kOff = 1,            // nursery switch off (law disabled, not a sensor fault)
  kNan = 2,            // reading is NaN
  kClockUnsynced = 3,  // wall clock not synced yet
  kStale = 4,          // reading older than kSteerSensorMaxAgeS
  kOutOfRange = 5,     // outside kBleTempMinC..kBleTempMaxC (B7)
  // R1 (2026-12-15): the two silences B7 does not cover. The
  // values 0-5 are B7's and never move — the YAML global
  // steer_sensor_reason stores the raw int, and a renumber
  // would silently reinterpret a stale reason. Build 56
  // retires 8 (the manual-pair law is gone) and adds 9; the
  // old values 0-7 still never move. The law writes the 400A
  // manual pair from the poll cache, so a missing or too-old
  // row base is a different silence from a bad sensor reading,
  // and a guard refusal after the checks pass is a third one:
  // each needs its own reason or the C1 diagnosis ("why did
  // the law not move the pair at 03:47?") is unanswerable from
  // the status entity.
  kRowCacheStale = 6,  // 400A manual row not cached yet, or its cache older than the 90 s write ceiling
  kWriteRefused = 7,   // row cache fresh, but the hub write-core refused the law's write
  // 8 (kInvalidManualPair) retired with the build-55 manual-pair
  // law: the law no longer validates an H/C pair, so the value
  // is never produced again — it stays unassigned, not reused.
  kInvalidThresholds = 9,  // target / heat-on / heat-off triple fails steer_thresholds_valid
  // Build 57 restores the manual pair as the call pair, so the
  // law validates it again — under a NEW value, 10, because 8
  // stays retired: a stale reason must never be reinterpreted.
  kInvalidManualPair = 10,  // manual heat/cool pair fails steer_manual_pair_valid
  // Build 61 (path #3, owner 2026-12-19): the wall has refused
  // the same 400A pair three times in a row — it is not
  // adopting the pair (not in Touch-N-Go Manual, or re-seeding
  // every write). A mismatch never sets a reason by itself; the
  // component counts them and the tick raises this reason when
  // the count reaches kComfortVerifyMismatchStuckThreshold.
  // Values 0-10 never move (a stale reason must never be
  // reinterpreted), so this takes the next free value, 11.
  kWallNotAdopting = 11,  // wall refused the same 400A pair 3x in a row
};

inline SteerSensorReason steer_sensor_reason(float t_c, int ble_age_s, int now_ts) {
  if (std::isnan(t_c))
    return SteerSensorReason::kNan;
  if (now_ts < kSteerClockMinEpoch)
    return SteerSensorReason::kClockUnsynced;
  if (ble_age_s < 0 || ble_age_s > kSteerSensorMaxAgeS)
    return SteerSensorReason::kStale;
  if (!steer_sensor_plausible_c(t_c))
    return SteerSensorReason::kOutOfRange;
  return SteerSensorReason::kOk;
}

// Display name for the log line and the R1 steering-status
// text sensor. kOff is "off" — the switch state, not a fault.
inline const char *steer_sensor_reason_name(SteerSensorReason r) {
  switch (r) {
    case SteerSensorReason::kOk:
      return "ok";
    case SteerSensorReason::kOff:
      return "off";
    case SteerSensorReason::kNan:
      return "BLE NaN";
    case SteerSensorReason::kClockUnsynced:
      return "clock unsynced";
    case SteerSensorReason::kStale:
      return "BLE stale";
    case SteerSensorReason::kOutOfRange:
      return "BLE out of range";
    case SteerSensorReason::kRowCacheStale:
      return "row cache stale";
    case SteerSensorReason::kWriteRefused:
      return "write refused";
    case SteerSensorReason::kInvalidThresholds:
      return "invalid thresholds";
    case SteerSensorReason::kInvalidManualPair:
      return "invalid manual pair";
    case SteerSensorReason::kWallNotAdopting:
      return "wall not adopting";
  }
  return "unknown";
}

// Text for the HA steering-status text sensor (R1): the same
// reason as steer_sensor_reason_name(), except a stale BLE
// reading carries its age ("BLE stale 912 s") — the C1
// diagnosis ("was the sensor silent for minutes or for
// hours?") is answered by the entity itself, not by digging
// through logs — and NaN shows as plain "NaN" on the entity
// rather than the log's "BLE NaN".
inline std::string steer_status_text(SteerSensorReason r, int ble_age_s) {
  if (r == SteerSensorReason::kStale) {
    if (ble_age_s == INT32_MAX)
      return "BLE not seen yet";  // age sentinel: no reading since boot
    return "BLE stale " + std::to_string(ble_age_s) + " s";
  }
  if (r == SteerSensorReason::kNan)
    return "NaN";
  return steer_sensor_reason_name(r);
}

// R3 (owner, 2026-12-15) — dead-man vs nursery steering mutual
// exclusion. Both write the manual pair through the same
// write_activity_pair(): the dead-man writes the parked H-D/C+D pair
// when the HA heartbeat goes stale, the steering law writes its
// own pair on a state change, a manual-number change, or after
// a reset (build 57: no longer every 30 s — a steady-state
// tick adopts a manual wall edit instead of overwriting it).
// Without a rule the dead-man can kill a call the law just started
// (a heat call at target 73 parks
// a heat call writes H rather than its parked H-D, so the dead-man
// would "rescue" it back to 68) — and the law would then rewrite
// its pair one tick later, so the two would fight once per
// outage. The rule: while steering is enabled AND its sensor
// reading is usable, steering owns the pair and the dead-man
// stands down. The sensor test matters, not just the switch: a
// live sensor is what makes the law able to govern, and the BLE
// sensor is read by the node itself, so it usually stays live
// through an HA outage. When the sensor is unusable (stale, NaN,
// out of range, clock unsynced) the law is silent and the
// dead-man may write — a stranded pair is exactly what it exists
// to rescue. Standing down must NOT consume the dead-man's
// once-per-outage shot (the caller leaves deadman_fired clear),
// so a sensor that goes stale later still gets a rescue.
inline bool deadman_may_write(bool steering_on, SteerSensorReason sensor_reason) {
  return !(steering_on && sensor_reason == SteerSensorReason::kOk);
}

// Build 60 (A2, four-agent review): the may_write gate above
// starts a NEW rescue only. A rescue already queued
// (requested, not yet verified on the wall) must be COMPLETED
// even if the sensor revived meanwhile — a dropped parked frame
// must not strand the baseline. While the law calls, the law
// owns the pair and the outstanding rescue waits; while the law
// is idle, the rescue is re-issued until the wall holds the
// parked pair. (The bug: the gate was re-checked every tick, so
// a sensor that revived before the confirmation abandoned the
// rescue — requested stayed true, but no tick ever re-issued
// the write.)
inline bool deadman_rescue_may_write(bool requested, bool steering_on, SteerSensorReason sensor_reason,
                                     int steer_state) {
  if (!requested)
    return deadman_may_write(steering_on, sensor_reason);
  return !steering_on || steer_state == kSteerIdle;
}

// The wall pair is a pure function of (state, target, manual
// heat, manual cool) — build 57 (owner, 2026-12-18): the CALL
// pair is exactly the owner's manual pair (H, C), as he set it
// in HA; the law only decides WHEN to call/stop, the pair
// decides WHAT is written. Build 58 (owner, 2026-12-19): the
// IDLE (parked) pair is the owner's too — (manual_heat - 4,
// manual_cool + 4), D = 4. The owner sets the parked pair in
// HA with the manual numbers; the target no longer computes
// any pair, it only sets the thresholds. (Build 57 parked at
// (target-4, target+4) — carried over from build 56, where
// there were no manual numbers at all. That was wrong: with
// H=75/C=79 the parked pair must be (71, 83), not (68, 76).)
//   heat call: (manual_heat, manual_cool)
//   idle:      (manual_heat-4, manual_cool+4)
//   cool call: (manual_heat, manual_cool)
// The manual numbers are rounded once (lroundf, halves away
// from zero). A non-finite target refuses (-1, -1): the pair
// builder never emits a guess, so the dead-man's "parked first
// < 0" check and the law's row-cache check both treat it as
// "no pair". An invalid manual pair (see
// steer_manual_pair_valid) refuses ALL states the same way
// (-1, -1), idle included — the law can no longer park
// without valid manual numbers. In practice the yaml on_boot
// repair and the number guards keep H/C valid, so this is a
// guard, not a path. The clamps pin the parked pair inside
// the writable 50..99 band and repair the deadband only if
// the clamp actually narrowed it. The manual pair is NOT
// clamped: its range (H 40..85, C 60..99) is the owner's,
// enforced by the yaml guard and by steer_manual_pair_valid —
// the pair builder never rewrites the owner's numbers.
inline bool steer_manual_pair_valid(float heat_f, float cool_f) {
  return std::isfinite(heat_f) && std::isfinite(cool_f) && heat_f >= 40.0f && heat_f <= 85.0f &&
         cool_f >= 60.0f && cool_f <= 99.0f && cool_f >= heat_f + 3.0f;
}

inline std::pair<int, int> steer_pair(int state, float target, float manual_heat, float manual_cool) {
  if (!std::isfinite(target))
    return {-1, -1};
  if (!steer_manual_pair_valid(manual_heat, manual_cool))
    return {-1, -1};
  if (state == kSteerHeat || state == kSteerCool)
    return {(int) lroundf(manual_heat), (int) lroundf(manual_cool)};
  int ph = (int) lroundf(manual_heat) - 4;
  int pc = (int) lroundf(manual_cool) + 4;
  // Clamp the lower heat rail first, then the upper cool rail.
  // Repair a deadband only if the clamp actually narrowed it.
  if (ph < 50) {
    ph = 50;
    pc = std::max(pc, ph + 3);
  }
  if (pc > 99) {
    pc = 99;
    ph = std::min(ph, pc - 3);
  }
  return {ph, pc};
}

// Build 61 (owner, 2026-12-19 — re-seed adopt gate): a wall row
// equal to one of the wall's schedule profiles (home/away/sleep/
// wake, activities 0-3 of the 400A row) is a RE-SEED, not a hand
// edit — the wall re-seeds its Manual slot from the active
// profile whenever the user enters manual mode or the profile
// changes. Adopting it would copy the schedule's numbers into
// the owner's manual pair (a re-seed to a 73/79 profile would
// set H=73). The tick treats such a row as a re-seed and
// re-asserts the law's pair instead of adopting. The false
// positive is a hand edit to exactly a profile value: it is
// overwritten too, and the owner can put it back — or set H/C
// in HA instead, or steer off while hand-driving the wall.
inline bool steer_pair_matches_profile(std::pair<int, int> row, const std::pair<int, int> profiles[4]) {
  for (int i = 0; i < 4; i++)
    if (row == profiles[i])
      return true;
  return false;
}

// Build 57 (owner, 2026-12-18) — who owns the wall pair on a
// tick. The 30 s law tick recomputes the pair it wants and
// compares it with the pair the wall actually serves (the poll
// cache). Build 56 re-asserted its computed pair on ANY
// divergence, so a manual edit at the wall (the owner raised
// HEAT TO to 75) was overwritten back to 73 one tick later.
// The rule now: the pair is written on a law state change, on
// a manual-number change while the law is calling, or when no
// pair was ever written (first tick after boot, or invalidated
// by a switch-off reset / dead-man write). A divergence with
// no law-side change means the wall row moved under us — a
// manual edit — and the node ADOPTS it into the manual
// numbers instead of overwriting it. The adoption test is the
// row itself: the cached pair must differ from the pair
// cached on the previous tick (prev_cached), so a pair the law
// already saw — an adopted pair, or a write still in flight —
// is never "adopted" twice and never re-asserted. A
// divergence where the desired pair was never successfully
// written (an earlier write was refused) is retried, not
// adopted: adopting there would bless a pair the law never
// managed to write — and the retry check MUST come before the
// wall-holds-the-manual-pair rule below (build 58 stop-stick
// defect: a refused parked write left the wall on the call
// pair, the rule returned kNothing forever, and the stop never
// landed). The wall already holding the owner's pair is steady
// state, not a divergence: nothing to do, whatever the law
// state — EXCEPT on a state change, and EXCEPT when the
// desired pair was never written: entering idle must write
// the parked pair even when the wall holds the manual pair,
// or the wall keeps calling heat on its corridor sensor and
// the stop never lands (D12). So the state change AND the
// retry are checked BEFORE the wall-holds-the-manual-pair
// rule.
// Build 59: the adapter also acknowledges an adopted pair as the
// current law intent, and invalidates an unsuccessful disarmed write
// before calling this decision. written (-1,-1) means no acknowledged
// intent yet, or invalidated by a reset, dead-man or failed write.
// prev_cached (-1,-1)
// means "no row seen yet this boot".
//   parked: the idle (parked) pair, for the adopt gate — a
//     row at or below its heat byte (heat call) or at or
//     above its cool byte (cool call) is a stop, never an
//     adoption (build 59).
//   write_in_flight: the hub's verification has not judged
//     the law's last write yet — while true, a moved row is
//     not adopted (build 59).
enum class SteerPairAction : uint8_t { kNothing = 0, kWrite = 1, kAdopt = 2 };
struct SteerPairDecision {
  SteerPairAction action;
  int heat_f;  // kWrite: pair to write; kAdopt: pair to adopt into the manual numbers; kNothing: -1
  int cool_f;
};
inline SteerPairDecision steer_pair_decision(int state, int prev_state, bool manual_changed,
                                             std::pair<int, int> desired, std::pair<int, int> written,
                                             std::pair<int, int> cached, std::pair<int, int> prev_cached,
                                             float manual_heat, float manual_cool,
                                             std::pair<int, int> parked, bool write_in_flight) {
  if (desired == cached)
    return {SteerPairAction::kNothing, -1, -1};
  // A state change always writes the new pair: this is what
  // stops the wall's call on entering idle, and starts the
  // call on entering heat/cool — even when the wall holds the
  // owner's manual pair.
  if (state != prev_state)
    return {SteerPairAction::kWrite, desired.first, desired.second};
  // BUILD 58 BUG NOTE (owner, 2026-12-19 — stop-stick defect):
  // a single refused write of the parked pair — most often the
  // 10 s hub rate limit — left written holding the call pair
  // while the wall held it too (cached == manual), and the
  // "wall holds the owner's pair" rule below returned kNothing
  // forever: the stop was never retried, the wall stayed on
  // the call pair, and the status went back to ok. The retry
  // check MUST come before that rule: a desired pair that was
  // never successfully written is retried, not treated as
  // steady state. This also covers "nothing was ever written"
  // (boot, or invalidated by a reset/dead-man write), which
  // used to be a separate rule below.
  if (written != desired)
    return {SteerPairAction::kWrite, desired.first, desired.second};
  const int mh = (int) lroundf(manual_heat), mc = (int) lroundf(manual_cool);
  // BUILD 61 (owner, 2026-12-19 — wall re-seed defect, found in
  // the review of the 03:31 incident): the law's park verified on
  // the wall, then the wall re-seeded its Manual slot from the
  // active profile back to the owner's pair — and the rule below
  // blessed it as steady state forever, so the wall kept calling
  // heat on its corridor sensor with the status at ok. A row that
  // MOVED to the owner's pair while the law's acknowledged intent
  // is a different pair is re-asserted, not blessed: the law's
  // pair goes back out.
  //
  // The move guard (cached != prev_cached) is the whole point:
  // the row that did NOT move is the tick-after-adoption steady
  // state — adoption sets the manual numbers to the row it
  // adopted, so without the guard the tick after EVERY adoption
  // would overwrite the just-adopted edit and revert the merged
  // build-59 preserve-wall-edits behaviour (PR #67). A re-seed
  // is a move; the post-adoption steady state is not. The two
  // are indistinguishable in the moved case — a hand edit to
  // exactly the manual numbers is overwritten too, and the owner
  // can put it back; any other hand edit still adopts below.
  // (written == desired and cached != written hold here: the
  // rules above took every other shape.)
  if (cached != prev_cached && cached.first == mh && cached.second == mc)
    return {SteerPairAction::kWrite, desired.first, desired.second};
  // The wall already holds the owner's pair (a manual edit the
  // law adopted, or the owner driving the wall by hand): the
  // law writes only on its next state change — unless the row
  // just moved there, which the rule above re-asserts.
  if (cached.first == mh && cached.second == mc)
    return {SteerPairAction::kNothing, -1, -1};
  // New manual numbers while the law is idle: remembered for
  // the next call, the wall keeps the valid pair it holds.
  if (manual_changed && state == kSteerIdle &&
      steer_manual_pair_valid((float) cached.first, (float) cached.second))
    return {SteerPairAction::kNothing, -1, -1};
  if (manual_changed && state != kSteerIdle)
    return {SteerPairAction::kWrite, desired.first, desired.second};
  if (written == desired && cached != prev_cached) {
    // Steady state, the law already wrote this pair, but the
    // wall row moved: a manual edit. Adopt it — unless the
    // wall holds a pair the manual numbers cannot represent
    // (deadband broken, out of range), in which case re-assert
    // the law's pair instead of blessing garbage.
    //
    // What "never overwrite it" means (build 59, Codex,
    // merged as PR #67 — preserve wall edits): the adopt
    // preserves the owner's edit, not just the numbers. The
    // tick acknowledges the NEW computed pair as `written`
    // (the parked pair while idle, the call pair while
    // calling), so the next tick sees written == desired and
    // the row unmoved and writes nothing — the edit stands
    // until the next state transition. While calling, the row
    // is preserved the same way: the call pair equals the
    // adopted pair. Residual (documented in the PR): with
    // the wall at the adopted heat byte above the corridor,
    // the wall keeps calling for heat while the law is idle,
    // and the nursery can overshoot heat_off — the owner's
    // explicit edit wins; the law re-asserts its pair only
    // on the next state transition.
    //
    // BUILD 59 (owner, 2026-12-19 — adopt gates): two moves
    // are never adoptions. First, while the law's own write
    // is still in flight (write_in_flight: the hub's
    // verification has not judged it yet), the row that moved
    // under it is not yet evidence of a manual edit — wait
    // for the verdict instead of blessing a row our own
    // write may still overwrite. Second, a VALID row with a
    // parked byte on EITHER side — heat at or below the
    // parked heat byte, or cool at or above the parked cool
    // byte — is a STOP, not a call pair, in ANY state: the
    // owner stopped the heat/cool by hand (or the dead-man
    // parked it), and adopting it as the manual pair would
    // rewrite the owner's numbers with a pair that cannot
    // call and wedge the law in its calling state forever.
    // In Idle the check is what stops a hand stop from
    // becoming the manual pair (the emulated-bus cold
    // nursery case: the wall parked at (71, 83) adopted as
    // H=71/C=83 would have made every later call write the
    // parked pair). A clean hand edit — both bytes on the
    // calling side of the parked pair — still adopts.
    // GARBAGE (an invalid pair) is re-asserted, not left:
    // the parked check runs only inside the valid branch,
    // so a deadband-broken row like (70, 71) still gets
    // the law's pair written over it.
    // The wall stays parked; the state machine moves the law
    // to Idle on the next tick (steer_next_state, parked-row
    // rule) when it was calling.
    if (write_in_flight)
      return {SteerPairAction::kNothing, -1, -1};
    if (steer_manual_pair_valid((float) cached.first, (float) cached.second)) {
      if (cached.first <= parked.first || cached.second >= parked.second)
        return {SteerPairAction::kNothing, -1, -1};
      return {SteerPairAction::kAdopt, cached.first, cached.second};
    }
    return {SteerPairAction::kWrite, desired.first, desired.second};
  }
  // The row has not moved since the last tick: a write is in
  // flight, or the poll cache lags it. Wait — do not write
  // the same pair twice. Reached only with written == desired:
  // the retry above took every written != desired case, and
  // the adopt rule above took every row-moved case.
  return {SteerPairAction::kNothing, -1, -1};
}

// Adoption precedes normal hysteresis. The blower tail alone never adopts a
// parked byte, including the lower clamp. A colder sensor can always start.
// An invalid threshold triple freezes the state machine: the yaml
// rejects bad sets and records kInvalidThresholds, and the core
// never moves on a triple it cannot trust.
//
// BUILD 59 (owner, 2026-12-19 — state-machine hunt):
//   parked-row rule: a wall row parked (by hand, or by the
//     dead-man) while the law is calling means the call is
//     over — the law goes Idle instead of re-asserting the
//     call pair or adopting the parked row as the manual
//     pair. Heat reads the heat byte (stored <= parked
//     heat), Cool the cool byte (stored >= parked cool).
//     The rule runs AFTER the hysteresis chain, so a
//     Heat -> Idle move cannot fall through to a Cool entry
//     on the same tick. It fires ONLY when the law wrote
//     the call pair (written == manual pair), the row is
//     fresh, AND no steering write is outstanding
//     (write_settled): a call the law JUST started has not
//     reached the wall yet, so the cached row still shows
//     the old parked/reset byte — killing the call on
//     that byte would flap Idle/Heat every tick until the
//     next poll. A row polled before the write is older
//     than one tick (30 s) by the next tick, so the 15 s
//     freshness gate is what separates "the owner stopped
//     it" from "the write has not landed in the cache yet"
//     — and a write the drain DROPPED disarms its
//     verification, so the freshness gate alone cannot
//     tell it from a real stop: the tick's pending flag
//     (steer_write_pending, still set until the tick's
//     pending-settle runs) is what blocks the rule until
//     the dropped write is invalidated and retried. The
//     tick calls the state machine BEFORE that settle, so
//     the flag — not the settled `written` — is the input
//     here. A write that verified but whose flag the tick
//     has not cleared yet only delays detection by one
//     tick. written_heat_f / written_cool_f: -1 while the
//     law has not written a pair (fresh boot, or a refused
//     write) — the rule never fires then.
//   adoption freshness: both adoption branches (blower,
//     compressor) read the poll cache, which can lag the
//     wall by up to one 45 s poll interval — a wall edit
//     inside the interval is invisible. Adoption fires only
//     on a row younger than kSteerAdoptMaxRowAgeMs (15 s);
//     the sensor-driven hysteresis entries do not depend on
//     the row and are not gated.
//   adoption guard: the blower branch additionally requires
//     the stored heat byte to be at least the manual heat —
//     the wall must really hold the call pair. The reset
//     pair (target) and any hand edit below the manual heat
//     no longer adopt. Design decision (documented in the
//     PR): this also stops adopting a call the wall's own
//     schedule re-seeded below the manual heat — the wall
//     in this house runs in Manual hold, so no schedule call
//     exists to adopt; if the schedule is ever used, the
//     guard needs a schedule-aware form.
//   mode gates: the temperature entries are blind to the
//     wall mode no longer — Heat entries (hysteresis and
//     blower adoption) need Heat/Auto (or an unknown mode),
//     Cool entries (hysteresis and compressor adoption)
//     need Cool/Auto (or unknown). The stops are never
//     gated: stopping must always work.
//   compressor branch: requires Idle, like the blower
//     branch — a direct Heat -> Cool jump used to skip the
//     stop and the parked-pair write.
//   mode: -1 unknown (fail open — a missing mode row must
//     not freeze the law); row_age_ms: UINT32_MAX unknown
//     (adoption blocked — an unaged row is not evidence).
//   stored_heat_f / stored_cool_f: -1 while the row is not
//     cached (the yaml returns early there, so the core
//     only sees them from direct callers).
constexpr uint32_t kSteerAdoptMaxRowAgeMs = 15000;
inline int steer_next_state(int state, float sensor_f, float target, float heat_on, float heat_off,
                            int compressor, int blower_rpm, int stored_heat_f, int stored_cool_f,
                            float manual_heat, float manual_cool, int mode, uint32_t row_age_ms,
                            int written_heat_f, int written_cool_f, bool write_settled) {
  if (!steer_thresholds_valid(target, heat_on, heat_off))
    return state;
  const float cool_on = steer_cool_on_f(target, heat_on);
  const float cool_off = steer_cool_off_f(target, heat_off);
  const auto parked = steer_pair(kSteerIdle, target, manual_heat, manual_cool);
  const int parked_heat = parked.first;
  const int parked_cool = parked.second;
  const bool mode_allows_heat = (mode < 0 || mode == (int) kModeHeat || mode == (int) kModeAuto);
  const bool mode_allows_cool = (mode < 0 || mode == (int) kModeCool || mode == (int) kModeAuto);
  const bool row_fresh = row_age_ms <= kSteerAdoptMaxRowAgeMs;
  if (compressor == 1 && state == kSteerIdle && sensor_f > cool_off && mode_allows_cool && row_fresh)
    state = kSteerCool;
  else if (compressor == 0 && blower_rpm > 0 && state == kSteerIdle && sensor_f < heat_off &&
           stored_heat_f > target - 2 && stored_heat_f > parked_heat &&
           stored_heat_f >= (int) lroundf(manual_heat) && mode_allows_heat && row_fresh)
    state = kSteerHeat;
  if (state == kSteerHeat && sensor_f >= heat_off)
    state = kSteerIdle;
  else if (state == kSteerCool && sensor_f <= cool_off)
    state = kSteerIdle;
  else if (state == kSteerIdle && sensor_f <= heat_on && mode_allows_heat)
    state = kSteerHeat;
  else if (state == kSteerIdle && sensor_f >= cool_on && mode_allows_cool)
    state = kSteerCool;
  // Parked row while calling: the call is over. The law goes
  // Idle — the pair decision then writes the parked pair on
  // the state-change tick, and the adopt gate (build 59,
  // block 2) never blesses the parked row as the manual pair.
  // This runs LAST, after the hysteresis chain, so a
  // Heat -> Idle move here cannot fall through to a Cool
  // entry on the same tick — a single tick never jumps
  // between the two call states (the else-if chain above
  // already guarantees that for the stops; this rule must
  // not re-open the jump through the back door).
  // Gated on the law having written the call pair (see the
  // header note): a just-started call must not be killed by
  // the stale parked byte the cache still holds — and a
  // write still outstanding (dropped, or awaiting readback)
  // must not be judged by that byte either.
  const bool wrote_call_pair = written_heat_f == (int) lroundf(manual_heat) &&
                               written_cool_f == (int) lroundf(manual_cool);
  if (wrote_call_pair && row_fresh && write_settled) {
    if (state == kSteerHeat && stored_heat_f >= 0 && stored_heat_f <= parked_heat)
      state = kSteerIdle;
    else if (state == kSteerCool && stored_cool_f >= 0 && stored_cool_f >= parked_cool)
      state = kSteerIdle;
  }
  return state;
}

// Switch-off reset (owner, 2026-12-10; build 54 shape,
// restored in build 56): the pair gap is an Auto-mode
// concept, so Heat writes heat alone, Cool writes cool alone,
// and Auto/Off/Fan Only (or an unknown/stale mode) write the
// pair target / target + 3. A non-finite target falls back to
// 72 (kSteerFallbackTargetF); out-of-band targets clamp to
// 50..99, and the pair clamp pulls heat down so cool stays
// <= 99. The reset always writes: there is no invalid pair
// to refuse, only a target to fall back from.
struct SteerOffReset {
  bool write_heat;
  int heat_f;
  bool write_cool;
  int cool_f;
};

inline SteerOffReset steer_off_reset(int mode, float target_f) {
  if (!std::isfinite(target_f))
    target_f = kSteerFallbackTargetF;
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
