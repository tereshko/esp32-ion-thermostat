// Emulated-bus end-to-end tests (pure C++, no ESPHome host
// platform needed).
//
// A fake Ion wall in this file serves canned 400A/4605 reads from
// the real captures in tests/vectors/, records every write frame
// byte-for-byte, and adopts written rows the way the real wall
// does (full-row store; a short write zero-fills the fields its
// frame does not cover — docs/WRITE-4605-SEMANTICS.md §1).
// A BusClient models the production write-core's guard order
// exactly as written in firmware/components/infinitesp/
// infinitesp.cpp (write_comfort_bytes_ / write_sysctrl_mode_):
// SAM on -> range -> row cached -> cache fresh (90 s) ->
// equality no-op -> deadband (comfort pair writes) -> bus
// healthy (reply within 60 s) -> rate limit (10 s) -> queue
// one full-row func-0x0C frame + write-through cache + arm
// post-write verification. The steering law and the switch-off
// reset then drive that client, so a nursery temperature ends
// up as bytes on the emulated wall and is read back.
//
// What this file does NOT test: the real ESPHome component over
// a PTY (that is tests/host/), and the wall's own internals —
// the FakeWall's adoption rule is a model of the documented
// store behavior, not a second thermostat.
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "steer_pair_fixtures.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

namespace {

constexpr uint8_t kAddrTstat = 0x20;
constexpr uint8_t kAddrSam = 0x92;  // host-test YAML sam_address
constexpr uint8_t kFuncRead = 0x0B;
constexpr uint8_t kFuncReply = 0x06;
constexpr uint8_t kFuncWrite = 0x0C;
constexpr uint16_t kRegComfort = 0x400A;
constexpr uint16_t kRegSysctrl = 0x4605;
constexpr uint32_t kMaxCacheAgeMs = 90000;   // MANUAL_WRITE_MAX_CACHE_AGE_MS
constexpr uint32_t kBusHealthMaxMs = 60000;  // BUS_HEALTH_MAX_REPLY_AGE_MS
constexpr uint32_t kWriteMinIntervalMs = 10000;  // COMFORT/SYSCTRL_WRITE_MIN_INTERVAL_MS

std::vector<uint8_t> row400a() {
  return std::vector<uint8_t>(kRow400A_20261030, kRow400A_20261030 + sizeof(kRow400A_20261030));
}

std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

// Frame helpers: the client and the wall both speak the core codec.
std::vector<uint8_t> read_frame(uint16_t reg) {
  return build_frame(kAddrTstat, 0x01, kAddrSam, 0x01, kFuncRead,
                     {0x00, (uint8_t) (reg >> 8), (uint8_t) (reg & 0xFF)});
}

std::vector<uint8_t> write_frame(uint16_t reg, const std::vector<uint8_t> &row) {
  std::vector<uint8_t> payload = {0x00, (uint8_t) (reg >> 8), (uint8_t) (reg & 0xFF)};
  payload.insert(payload.end(), row.begin(), row.end());
  return build_frame(kAddrTstat, 0x01, kAddrSam, 0x01, kFuncWrite, payload);
}

// ------------------------------------------------------------
// FakeWall: serves reads, records writes, adopts rows.
// ------------------------------------------------------------
class FakeWall {
 public:
  FakeWall() : row400a_(row400a()), row4605_(row4605()) {}

  // Feed one wire frame to the wall; returns the reply frame
  // (empty when the wall stays silent: bad CRC, foreign dst,
  // unknown register).
  std::vector<uint8_t> handle(const std::vector<uint8_t> &wire) {
    if (!frame_crc_valid(wire.data(), wire.size()))
      return {};
    BusFrame f;
    if (!parse_frame(wire.data(), wire.size(), f))
      return {};
    if (f.dst != kAddrTstat || f.src != kAddrSam)
      return {};
    if (f.func == kFuncRead && f.payload.size() == 3) {
      uint16_t reg = (uint16_t) ((f.payload[1] << 8) | f.payload[2]);
      reads_++;
      if (reg == kRegComfort)
        return reply(reg, row400a_);
      if (reg == kRegSysctrl)
        return reply(reg, row4605_);
      return {};  // absent table: the real wall stays silent here
    }
    if (f.func == kFuncWrite && f.payload.size() >= 3) {
      uint16_t reg = (uint16_t) ((f.payload[1] << 8) | f.payload[2]);
      writes_.push_back(wire);
      std::vector<uint8_t> data(f.payload.begin() + 3, f.payload.end());
      if (reg == kRegComfort)
        adopt(row400a_, data);
      else if (reg == kRegSysctrl)
        adopt(row4605_, data, /*hole_at_27=*/true);
      return {};  // this dialect has no write ACK
    }
    return {};
  }

  const std::vector<uint8_t> &row400a_stored() const { return row400a_; }
  const std::vector<uint8_t> &row4605_stored() const { return row4605_; }
  const std::vector<std::vector<uint8_t>> &writes() const { return writes_; }
  size_t write_count(uint16_t reg) const {
    size_t n = 0;
    for (const auto &w : writes_) {
      BusFrame f;
      if (parse_frame(w.data(), w.size(), f) && f.payload.size() >= 3 &&
          ((f.payload[1] << 8) | f.payload[2]) == reg)
        n++;
    }
    return n;
  }
  // Test seam: a live byte on the wall may move on its own
  // (byte 21 of 4605 flaps on the real wall).
  void poke4605(size_t off, uint8_t value) { row4605_.at(off) = value; }

 private:
  std::vector<uint8_t> reply(uint16_t reg, const std::vector<uint8_t> &row) const {
    std::vector<uint8_t> payload = {0x00, (uint8_t) (reg >> 8), (uint8_t) (reg & 0xFF)};
    payload.insert(payload.end(), row.begin(), row.end());
    return build_frame(kAddrSam, 0x01, kAddrTstat, 0x01, kFuncReply, payload);
  }

  // The wall's store (WRITE-4605-SEMANTICS.md §1): every member
  // of the table is written on every write; a member the frame
  // does not cover is written as zeros, never skipped. The one
  // exception is 4605 row[27], the DIR-A hole: no member owns it,
  // so a write never touches it.
  static void adopt(std::vector<uint8_t> &stored, const std::vector<uint8_t> &data,
                    bool hole_at_27 = false) {
    size_t covered = data.size() < stored.size() ? data.size() : stored.size();
    for (size_t i = 0; i < stored.size(); i++) {
      if (hole_at_27 && i == 27)
        continue;
      stored[i] = i < covered ? data[i] : 0;
    }
  }

  std::vector<uint8_t> row400a_;
  std::vector<uint8_t> row4605_;
  std::vector<std::vector<uint8_t>> writes_;
  size_t reads_{0};
};

// ------------------------------------------------------------
// BusClient: the production write-core's guard order, over the
// fake bus. now_ms is a manual clock so guard boundaries are
// hit exactly.
// ------------------------------------------------------------
enum class Verify { kNone, kVerified, kMismatch, kTooShort };

class BusClient {
 public:
  bool sam_enabled = true;

  // Poll one register: send the read frame, store the reply row
  // with a freshness stamp, stamp the last-reply clock.
  bool poll(FakeWall &wall, uint16_t reg, uint32_t now_ms) {
    std::vector<uint8_t> reply = wall.handle(read_frame(reg));
    if (reply.empty() || !frame_crc_valid(reply.data(), reply.size()))
      return false;
    BusFrame f;
    if (!parse_frame(reply.data(), reply.size(), f))
      return false;
    if (f.src != kAddrTstat || f.func != kFuncReply || f.payload.size() != 3 + kComfortRowSize)
      return false;
    if (((f.payload[1] << 8) | f.payload[2]) != reg)
      return false;
    std::vector<uint8_t> row(f.payload.begin() + 3, f.payload.end());
    if (reg == kRegComfort) {
      row400a_ = row;
      has400a_ = true;
      stamp400a_ = now_ms;
    } else if (reg == kRegSysctrl) {
      row4605_ = row;
      has4605_ = true;
      stamp4605_ = now_ms;
    } else {
      return false;
    }
    has_reply_ = true;
    last_reply_ms_ = now_ms;
    return true;
  }

  // Mirror of write_comfort_bytes_ (production guard order).
  bool write_comfort(FakeWall &wall, uint8_t activity, int heat_f, int cool_f, int fan_mode,
                     uint32_t now_ms, bool deadband_exempt = false) {
    if (!sam_enabled)
      return false;
    if (activity >= kComfortActivityCount)
      return false;
    if (heat_f >= 0 && (heat_f < 40 || heat_f > 99))
      return false;
    if (cool_f >= 0 && (cool_f < 40 || cool_f > 99))
      return false;
    if (fan_mode >= 0 && fan_mode > kFanHigh)
      return false;
    if (heat_f < 0 && cool_f < 0 && fan_mode < 0)
      return true;  // nothing requested — vacuous no-op
    if (!has400a_ || row400a_.size() < kComfortRowSize)
      return false;
    if (!cache_is_fresh(has400a_, now_ms, stamp400a_, kMaxCacheAgeMs))
      return false;
    std::vector<uint8_t> new_row = row400a_;
    ComfortApplyResult applied = comfort_apply(new_row, activity, heat_f, cool_f, fan_mode);
    if (!applied.changed)
      return true;  // already holds the requested bytes — no write
    size_t base = (size_t) activity * kComfortEntrySize;
    if (applied.pair_changed && !deadband_exempt &&
        !comfort_pair_ok(new_row[base + 0], new_row[base + 1]))
      return false;
    if (!bus_healthy(reply_age_ms(now_ms), kBusHealthMaxMs))
      return false;
    if (!rate_limit_ok(last_comfort_write_ms_, now_ms, kWriteMinIntervalMs))
      return false;
    wall.handle(write_frame(kRegComfort, new_row));
    // Write-through: refresh the data, never the stamp.
    row400a_ = new_row;
    last_comfort_write_ms_ = now_ms;
    verify_pending_ = true;
    verify_reg_ = kRegComfort;
    verify_row_ = new_row;
    verify_activity_ = activity;
    return true;
  }

  // Mirror of write_sysctrl_mode_ (production guard order).
  bool write_mode(FakeWall &wall, uint8_t mode, uint32_t now_ms) {
    if (!sam_enabled)
      return false;
    if (mode > kModeFanOnly)
      return false;
    if (!has4605_ || row4605_.size() <= kSysctrlModeOffset)
      return false;
    if (!cache_is_fresh(has4605_, now_ms, stamp4605_, kMaxCacheAgeMs))
      return false;
    if (sysctrl_mode(row4605_) == (int) mode)
      return true;  // already holds the mode — no write
    if (!bus_healthy(reply_age_ms(now_ms), kBusHealthMaxMs))
      return false;
    if (!rate_limit_ok(last_sysctrl_write_ms_, now_ms, kWriteMinIntervalMs))
      return false;
    std::vector<uint8_t> new_row = row4605_;
    sysctrl_with_mode(new_row, mode);
    wall.handle(write_frame(kRegSysctrl, new_row));
    // Write-through: refresh the data, never the stamp.
    row4605_ = new_row;
    last_sysctrl_write_ms_ = now_ms;
    verify_pending_ = true;
    verify_reg_ = kRegSysctrl;
    verify_row_ = new_row;
    verify_activity_ = 0;
    return true;
  }

  // Post-write verification, mirroring handle_reply_: the next
  // real reply is compared against the queued row — full-row
  // equality for 400A, byte 8 only for 4605 (the rest of the
  // SYSCTRL row is live and may legitimately differ).
  Verify verify(FakeWall &wall, uint32_t now_ms) {
    if (!verify_pending_)
      return Verify::kNone;
    verify_pending_ = false;
    uint16_t reg = verify_reg_;
    if (!poll(wall, reg, now_ms))
      return Verify::kMismatch;
    if (reg == kRegSysctrl) {
      if (row4605_.size() <= kSysctrlModeOffset || verify_row_.size() <= kSysctrlModeOffset)
        return Verify::kTooShort;
      return row4605_[kSysctrlModeOffset] == verify_row_[kSysctrlModeOffset] ? Verify::kVerified
                                                                             : Verify::kMismatch;
    }
    if (row400a_.size() < verify_row_.size())
      return Verify::kTooShort;
    return std::vector<uint8_t>(row400a_.begin(), row400a_.begin() + verify_row_.size()) ==
                   verify_row_
               ? Verify::kVerified
               : Verify::kMismatch;
  }

  int manual_heat() const { return comfort_heat_f(row400a_, kActivityManual); }
  int manual_cool() const { return comfort_cool_f(row400a_, kActivityManual); }
  int manual_fan() const { return comfort_fan(row400a_, kActivityManual); }
  int mode() const { return sysctrl_mode(row4605_); }
  bool has_comfort() const { return has400a_; }
  bool has_sysctrl() const { return has4605_; }

 private:
  uint32_t reply_age_ms(uint32_t now_ms) const {
    if (!has_reply_)
      return UINT32_MAX;
    return now_ms - last_reply_ms_;
  }

  std::vector<uint8_t> row400a_;
  std::vector<uint8_t> row4605_;
  bool has400a_{false};
  bool has4605_{false};
  uint32_t stamp400a_{0};
  uint32_t stamp4605_{0};
  uint32_t last_reply_ms_{0};  // stamped on a real reply; see has_reply_
  bool has_reply_{false};       // the thermostat has answered a poll
  // (a separate flag, not a 0 sentinel: the manual clock legitimately
  // polls at now = 0, and production's 0-sentinel only works because
  // real millis() is never 0 at poll time)
  uint32_t last_comfort_write_ms_{0};
  uint32_t last_sysctrl_write_ms_{0};
  bool verify_pending_{false};
  uint16_t verify_reg_{0};
  std::vector<uint8_t> verify_row_;
  uint8_t verify_activity_{0};
};

// A polled, healthy client: both rows cached at now_ms = 0.
BusClient fresh_client(FakeWall &wall) {
  BusClient c;
  CHECK(c.poll(wall, kRegComfort, 0));
  CHECK(c.poll(wall, kRegSysctrl, 0));
  return c;
}

// Drive one steering tick through the bus: state -> pair ->
// manual-slot pair write. Returns the write result.
bool steer_tick(BusClient &c, FakeWall &wall, int &state, float sensor_f, float target_f,
                uint32_t now_ms) {
  int stored_heat = c.manual_heat();
  state = fixture_next(state, sensor_f, target_f, -1, -1, stored_heat);
  std::pair<int, int> p = fixture_pair(state, target_f);
  return c.write_comfort(wall, kActivityManual, p.first, p.second, -1, now_ms);
}

}  // namespace

// --- Reads ---------------------------------------------------

TEST(bus_read_serves_golden_rows) {
  FakeWall wall;
  BusClient c;
  // The read frames themselves are byte-exact: 0x92 -> 0x20,
  // func 0x0B, payload {00, reg_hi, reg_lo}, valid CRC.
  std::vector<uint8_t> req = read_frame(kRegComfort);
  CHECK_EQ(req[0], kAddrTstat);
  CHECK_EQ(req[2], kAddrSam);
  CHECK_EQ(req[7], kFuncRead);
  CHECK_EQ(req[8], 0x00);
  CHECK_EQ(req[9], 0x40);
  CHECK_EQ(req[10], 0x0A);
  CHECK(frame_crc_valid(req.data(), req.size()));
  CHECK(c.poll(wall, kRegComfort, 0));
  CHECK(c.poll(wall, kRegSysctrl, 0));
  // The cached rows are the captured rows, byte for byte.
  CHECK_EQ(c.manual_heat(), 0x47);  // 71 F, golden 400A manual heat
  CHECK_EQ(c.manual_cool(), 0x4C);  // 76 F, golden 400A manual cool
  CHECK_EQ(c.manual_fan(), 0x00);   // auto
  CHECK_EQ(c.mode(), 3);            // off, golden 4605 byte 8
  CHECK_EQ(wall.write_count(kRegComfort), 0u);
  CHECK_EQ(wall.write_count(kRegSysctrl), 0u);
  // A read to a table the wall does not serve stays unanswered.
  CHECK(!c.poll(wall, 0x1234, 0));
}

// --- Full-row RMW writes -------------------------------------

TEST(bus_rmw_write_preserves_untouched_bytes) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  // One byte requested: manual heat 71 -> 73, everything else
  // is the cached row. (73, not 74: against the cached cool
  // 76 the pair must keep its 3 F gap, so a lone 74 would be a
  // deadband refusal, not a write — see
  // bus_guard_deadband_violation_refuses.)
  CHECK(c.write_comfort(wall, kActivityManual, 73, -1, -1, 1000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  CHECK_EQ(wall.write_count(kRegSysctrl), 0u);
  const std::vector<uint8_t> &frame = wall.writes().back();
  CHECK_EQ(frame[7], kFuncWrite);
  CHECK(frame_crc_valid(frame.data(), frame.size()));
  // Payload is {00, 40, 0A} + the full 35-byte row.
  CHECK_EQ(frame.size(), 8u + 38u + 2u);
  CHECK_EQ(frame[8], 0x00);
  CHECK_EQ(frame[9], 0x40);
  CHECK_EQ(frame[10], 0x0A);
  std::vector<uint8_t> want = row400a();
  want[28] = 73;
  std::vector<uint8_t> got(frame.begin() + 11, frame.end() - 2);
  CHECK_BYTES(got, want);
  // The wall adopted exactly that row; the other four
  // activities are untouched.
  CHECK_BYTES(wall.row400a_stored(), want);
  for (size_t i = 0; i < 28; i++)
    CHECK_EQ(wall.row400a_stored()[i], row400a()[i]);
  for (size_t i = 31; i < 35; i++)
    CHECK_EQ(wall.row400a_stored()[i], row400a()[i]);
}

TEST(bus_manual_pair_write_bytes_28_29_30) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  // Pair write: manual heat 74 / cool 77 (target 73, heat call).
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK_EQ(wall.row400a_stored()[28], 74);
  CHECK_EQ(wall.row400a_stored()[29], 77);
  CHECK_EQ(wall.row400a_stored()[30], 0);  // fan untouched: auto
  // The frame is exactly the frame build_frame produces for
  // that row — header, payload and CRC.
  std::vector<uint8_t> want_row = row400a();
  want_row[28] = 74;
  want_row[29] = 77;
  CHECK_BYTES(wall.writes().back(), write_frame(kRegComfort, want_row));
  // Fan byte: circulation's LOW lands on byte 30 and nothing else.
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanLow, 11000));
  CHECK_EQ(wall.row400a_stored()[28], 74);
  CHECK_EQ(wall.row400a_stored()[29], 77);
  CHECK_EQ(wall.row400a_stored()[30], kFanLow);
  want_row[30] = kFanLow;
  CHECK_BYTES(wall.writes().back(), write_frame(kRegComfort, want_row));
  // And back to AUTO restores byte 30 only.
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanAuto, 21000));
  CHECK_EQ(wall.row400a_stored()[30], kFanAuto);
  CHECK_EQ(wall.row400a_stored()[28], 74);
  CHECK_EQ(wall.row400a_stored()[29], 77);
}

TEST(bus_noop_write_emits_no_frame) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  // The manual slot already holds 71/76/auto: asking for it
  // again is a vacuous success with no bus traffic.
  CHECK(c.write_comfort(wall, kActivityManual, 71, 76, kFanAuto, 1000));
  CHECK_EQ(wall.writes().size(), 0u);
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, -1, 1000));
  CHECK_EQ(wall.writes().size(), 0u);
}

// --- Mode writes ---------------------------------------------

TEST(bus_mode_write_all_five_modes_exact_frames) {
  // The golden 4605 row starts at mode 3 (off); every other
  // mode must produce the byte-identical golden frame for that
  // mode, with only byte 8 changed. Mode 3 itself is a no-op.
  const uint8_t modes[] = {kModeAuto, kModeHeat, kModeCool, kModeOff, kModeFanOnly};
  for (uint8_t mode : modes) {
    FakeWall wall;
    BusClient c = fresh_client(wall);
    CHECK(c.write_mode(wall, mode, 1000));
    if (mode == kModeOff) {
      CHECK_EQ(wall.write_count(kRegSysctrl), 0u);
      continue;
    }
    CHECK_EQ(wall.write_count(kRegSysctrl), 1u);
    std::vector<uint8_t> want_row = row4605();
    want_row[kSysctrlModeOffset] = mode;
    CHECK_BYTES(wall.writes().back(), write_frame(kRegSysctrl, want_row));
    CHECK_EQ(wall.row4605_stored()[kSysctrlModeOffset], mode);
    // Every other byte of the row is preserved on the wall.
    for (size_t i = 0; i < want_row.size(); i++) {
      if (i != kSysctrlModeOffset)
        CHECK_EQ(wall.row4605_stored()[i], row4605()[i]);
    }
  }
}

TEST(bus_mode_write_invalid_mode_refused) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  CHECK(!c.write_mode(wall, 5, 1000));
  CHECK(!c.write_mode(wall, 255, 1000));
  CHECK_EQ(wall.writes().size(), 0u);
}

// --- Post-write verification ---------------------------------

TEST(bus_readback_matches_written) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK_EQ(c.verify(wall, 2000), Verify::kVerified);
  CHECK_EQ(c.manual_heat(), 74);
  CHECK_EQ(c.manual_cool(), 77);
  // Mode write, verified the same way.
  CHECK(c.write_mode(wall, kModeHeat, 12000));
  CHECK_EQ(c.verify(wall, 13000), Verify::kVerified);
  CHECK_EQ(c.mode(), kModeHeat);
}

TEST(bus_verify_4605_ignores_live_bytes) {
  // Production verifies a mode write on byte 8 ONLY: the rest
  // of the SYSCTRL row is live (byte 21 flaps on the real wall)
  // and may legitimately differ from the written row.
  FakeWall wall;
  BusClient c = fresh_client(wall);
  CHECK(c.write_mode(wall, kModeHeat, 1000));
  wall.poke4605(21, 0x55);  // a live byte moves on the wall
  CHECK_EQ(c.verify(wall, 2000), Verify::kVerified);
  CHECK_EQ(c.mode(), kModeHeat);
}

TEST(bus_verify_mismatch_when_wall_does_not_adopt) {
  // The wall was edited at its own UI after our write: the
  // next read-back does not match the queued row.
  FakeWall wall;
  BusClient c = fresh_client(wall);
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  // Another node rewrote manual heat to 70 after our write:
  // the next read-back does not match the queued row.
  std::vector<uint8_t> other = row400a();
  other[28] = 70;
  other[29] = 77;
  wall.handle(write_frame(kRegComfort, other));
  CHECK_EQ(c.verify(wall, 2000), Verify::kMismatch);
  CHECK_EQ(c.manual_heat(), 70);
}

// --- Guards: refusals emit no bus write ----------------------

TEST(bus_guard_rate_limit_blocks_second_write) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  // 5 s later: still inside the 10 s window — refused.
  CHECK(!c.write_comfort(wall, kActivityManual, 72, 75, -1, 6000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  // At exactly 10 s after the last write: allowed again.
  CHECK(c.write_comfort(wall, kActivityManual, 72, 75, -1, 11000));
  CHECK_EQ(wall.write_count(kRegComfort), 2u);
  // Mode writes have their own 10 s stamp, independent of the
  // comfort one — a comfort write does not block a mode write.
  CHECK(c.write_mode(wall, kModeHeat, 11000));
  CHECK_EQ(wall.write_count(kRegSysctrl), 1u);
  CHECK(!c.write_mode(wall, kModeCool, 15000));
  CHECK_EQ(wall.write_count(kRegSysctrl), 1u);
}

TEST(bus_guard_stale_cache_refuses) {
  // The two clocks are independent: a 4605 poll refreshes the
  // global last-reply clock but NOT the 400A cache stamp, so
  // the cache gate can be isolated from the bus-health gate.
  FakeWall wall;
  BusClient c = fresh_client(wall);  // 400A stamped at now = 0
  CHECK(c.poll(wall, kRegSysctrl, 30000));  // last reply now 30000
  // At now = 90000 the 400A cache is exactly 90 s old (fresh)
  // and the last reply is exactly 60 s old (healthy): allowed.
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 90000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  // A fresh client whose 400A stamp is 91 s old is refused,
  // while the bus is healthy (last reply 51 s ago: the 4605
  // poll refreshed the reply clock, not the 400A stamp).
  FakeWall wall2;
  BusClient c2 = fresh_client(wall2);
  CHECK(c2.poll(wall2, kRegSysctrl, 40000));
  CHECK(!c2.write_comfort(wall2, kActivityManual, 74, 77, -1, 91000));
  CHECK_EQ(wall2.writes().size(), 0u);
  // Mirror image for the mode write: a 400A poll keeps the bus
  // healthy while the SYSCTRL stamp goes stale.
  FakeWall wall3;
  BusClient c3 = fresh_client(wall3);
  CHECK(c3.poll(wall3, kRegComfort, 40000));
  CHECK(!c3.write_mode(wall3, kModeHeat, 91000));
  CHECK_EQ(wall3.writes().size(), 0u);
  // No cache at all (never polled) is refused too.
  BusClient c4;
  CHECK(!c4.write_comfort(wall2, kActivityManual, 74, 77, -1, 1000));
  CHECK(!c4.write_mode(wall2, kModeHeat, 1000));
  CHECK_EQ(wall2.writes().size(), 0u);
}

TEST(bus_guard_unhealthy_bus_refuses) {
  FakeWall wall;
  BusClient c = fresh_client(wall);  // last reply at now = 0
  // The cache is still fresh (90 s) but the last thermostat
  // reply is 61 s old: the bus-health gate (60 s) refuses.
  CHECK(!c.write_comfort(wall, kActivityManual, 74, 77, -1, 61000));
  CHECK(!c.write_mode(wall, kModeHeat, 61000));
  CHECK_EQ(wall.writes().size(), 0u);
  // At exactly 60 s the bus is healthy and the write goes out.
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 60000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  // A client the thermostat never answered: refused outright.
  BusClient c2;
  CHECK(!c2.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
}

TEST(bus_guard_deadband_violation_refuses) {
  FakeWall wall;
  BusClient c = fresh_client(wall);  // manual pair 71/76
  // Heat alone to 74 would leave 74/76 (gap 1): refused.
  CHECK(!c.write_comfort(wall, kActivityManual, 74, -1, -1, 1000));
  // A pair with gap 2 is refused the same way.
  CHECK(!c.write_comfort(wall, kActivityManual, 74, 76, -1, 1000));
  // A pair with exactly gap 3 is the minimum legal write.
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  // A fan-only write skips the deadband: the pair it leaves
  // behind is the wall's, not ours.
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanLow, 11000));
  CHECK_EQ(wall.row400a_stored()[30], kFanLow);
}

TEST(bus_guard_range_and_sam_refusals) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  CHECK(!c.write_comfort(wall, kActivityManual, 39, -1, -1, 1000));
  CHECK(!c.write_comfort(wall, kActivityManual, -1, 100, -1, 1000));
  CHECK(!c.write_comfort(wall, kActivityManual, -1, -1, 4, 1000));
  CHECK(!c.write_comfort(wall, 5, 74, 77, -1, 1000));  // no activity 5
  CHECK_EQ(wall.writes().size(), 0u);
  // SAM emulation off: every write is refused at the first gate.
  c.sam_enabled = false;
  CHECK(!c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK(!c.write_mode(wall, kModeHeat, 1000));
  CHECK_EQ(wall.writes().size(), 0u);
}

TEST(bus_write_through_does_not_refresh_stamp) {
  // The freshness dialect (infinitesp_core.h): a write-through
  // store updates the data but never the stamp — if replies
  // for the register have died, the write gates must let the
  // cache go stale on schedule instead of writing from an
  // aging row forever.
  FakeWall wall;
  BusClient c = fresh_client(wall);  // stamped at now = 0
  CHECK(c.poll(wall, kRegSysctrl, 40000));  // reply clock only
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 50000));
  // The data moved (write-through), but the stamp is still 0:
  // at 91 s the cache is stale and the next write is refused —
  // the bus is healthy (last reply 51 s ago), so the refusal
  // is the stamp alone, even though a write landed 41 s ago.
  CHECK_EQ(c.manual_heat(), 74);
  CHECK(!c.write_comfort(wall, kActivityManual, 72, 75, -1, 91000));
  CHECK_EQ(wall.write_count(kRegComfort), 1u);
  // A real reply re-stamps: poll at 91 s, write at 92 s works.
  CHECK(c.poll(wall, kRegComfort, 91000));
  CHECK(c.write_comfort(wall, kActivityManual, 72, 75, -1, 92000));
  CHECK_EQ(wall.write_count(kRegComfort), 2u);
}

TEST(bus_refused_write_leaves_wall_unchanged) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  std::vector<uint8_t> before400a = wall.row400a_stored();
  std::vector<uint8_t> before4605 = wall.row4605_stored();
  // Deadband refusal, rate-limit refusal, stale-cache refusal:
  // none of them may move a byte on the wall or in the cache.
  CHECK(!c.write_comfort(wall, kActivityManual, 74, -1, -1, 1000));
  CHECK(c.write_comfort(wall, kActivityManual, 74, 77, -1, 1000));
  CHECK(!c.write_comfort(wall, kActivityManual, 72, 75, -1, 2000));
  CHECK(!c.write_mode(wall, 5, 1000));
  std::vector<uint8_t> want400a = before400a;
  want400a[28] = 74;
  want400a[29] = 77;
  CHECK_BYTES(wall.row400a_stored(), want400a);
  CHECK_BYTES(wall.row4605_stored(), before4605);
  // And the client's write-through cache holds exactly the one
  // accepted write, nothing else.
  CHECK_EQ(c.manual_heat(), 74);
  CHECK_EQ(c.manual_cool(), 77);
  CHECK_EQ(c.mode(), 3);
}

// --- Steering driving the emulated furnace -------------------

TEST(bus_steering_cold_nursery_drives_heat_pair) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  int state = kSteerIdle;
  const float target = 73.0f;
  // Nursery at 71.5 F: below target - 0.7, the law starts a
  // heat call; the call pair is the owner's manual pair
  // (75, 79), build 57 — not a pair computed from the target.
  CHECK(steer_tick(c, wall, state, 71.5f, target, 1000));
  CHECK_EQ(state, kSteerHeat);
  CHECK_EQ(wall.row400a_stored()[28], 75);
  CHECK_EQ(wall.row400a_stored()[29], 79);
  // The read-back shows the heat the wall adopted.
  CHECK_EQ(c.verify(wall, 2000), Verify::kVerified);
  CHECK_EQ(c.manual_heat(), 75);
  CHECK_EQ(c.manual_cool(), 79);
  // The room warms to 72.7 F (target - 0.3): the call stops
  // and the pair returns to the idle park (71, 83) on the wall
  // (build 58: the parked pair is (H-4, C+4), not target-4).
  CHECK(steer_tick(c, wall, state, 72.7f, target, 12000));
  CHECK_EQ(state, kSteerIdle);
  CHECK_EQ(wall.row400a_stored()[28], 71);
  CHECK_EQ(wall.row400a_stored()[29], 83);
  CHECK_EQ(c.verify(wall, 13000), Verify::kVerified);
}

TEST(bus_steering_warm_nursery_drives_cool_pair) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  int state = kSteerIdle;
  const float target = 73.0f;
  // Nursery at 74.0 F: above target + 0.7, the law starts a
  // cool call; the call pair is the owner's manual pair
  // (75, 79), build 57 — the same pair as a heat call.
  CHECK(steer_tick(c, wall, state, 74.0f, target, 1000));
  CHECK_EQ(state, kSteerCool);
  CHECK_EQ(wall.row400a_stored()[28], 75);
  CHECK_EQ(wall.row400a_stored()[29], 79);
  CHECK_EQ(c.verify(wall, 2000), Verify::kVerified);
  CHECK_EQ(c.manual_heat(), 75);
  CHECK_EQ(c.manual_cool(), 79);
  // The room cools to 73.3 F (target + 0.3): the call stops
  // and the pair returns to the idle park (71, 83).
  CHECK(steer_tick(c, wall, state, 73.3f, target, 12000));
  CHECK_EQ(state, kSteerIdle);
  CHECK_EQ(wall.row400a_stored()[28], 71);
  CHECK_EQ(wall.row400a_stored()[29], 83);
}

TEST(bus_steering_refused_write_leaves_furnace_unchanged) {
  // The law asks for a heat pair, but the bus-health gate
  // refuses (no reply for 61 s): the wall keeps the idle pair.
  FakeWall wall;
  BusClient c = fresh_client(wall);
  int state = kSteerIdle;
  CHECK(!steer_tick(c, wall, state, 71.5f, 73.0f, 61000));
  CHECK_EQ(state, kSteerHeat);  // the law still decided heat
  CHECK_EQ(wall.row400a_stored()[28], 71);
  CHECK_EQ(wall.row400a_stored()[29], 76);
  CHECK_EQ(wall.write_count(kRegComfort), 0u);
}

TEST(bus_steering_switch_off_reset_writes_correct_pair) {
  // The switch-off reset (owner, 2026-12-10) is mode-aware and
  // goes through the same write path: Heat writes heat only,
  // Cool writes cool only, Auto writes the pair target/+3.
  const float target = 72.0f;
  // Heat mode: heat := 72, cool untouched (76 stays 76).
  {
    FakeWall wall;
    BusClient c = fresh_client(wall);
    CHECK(c.write_mode(wall, kModeHeat, 1000));
    SteerOffReset r = fixture_reset(c.mode(), target);
    CHECK(r.write_heat);
    CHECK_EQ(r.heat_f, 72);
    CHECK(!r.write_cool);
    CHECK(c.write_comfort(wall, kActivityManual, r.write_heat ? r.heat_f : -1,
                          r.write_cool ? r.cool_f : -1, -1, 12000,
                          /*deadband_exempt=*/true));
    CHECK_EQ(wall.row400a_stored()[28], 72);
    CHECK_EQ(wall.row400a_stored()[29], 76);
    CHECK_EQ(c.verify(wall, 13000), Verify::kVerified);
  }
  // Cool mode: cool := 72, heat untouched (71 stays 71).
  {
    FakeWall wall;
    BusClient c = fresh_client(wall);
    CHECK(c.write_mode(wall, kModeCool, 1000));
    SteerOffReset r = fixture_reset(c.mode(), target);
    CHECK(!r.write_heat);
    CHECK(r.write_cool);
    CHECK_EQ(r.cool_f, 72);
    CHECK(c.write_comfort(wall, kActivityManual, r.write_heat ? r.heat_f : -1,
                          r.write_cool ? r.cool_f : -1, -1, 12000,
                          /*deadband_exempt=*/true));
    CHECK_EQ(wall.row400a_stored()[28], 71);
    CHECK_EQ(wall.row400a_stored()[29], 72);
    CHECK_EQ(c.verify(wall, 13000), Verify::kVerified);
  }
  // Auto mode: the pair 72/75, gap 3.
  {
    FakeWall wall;
    BusClient c = fresh_client(wall);
    CHECK(c.write_mode(wall, kModeAuto, 1000));
    SteerOffReset r = fixture_reset(c.mode(), target);
    CHECK(r.write_heat);
    CHECK_EQ(r.heat_f, 72);
    CHECK(r.write_cool);
    CHECK_EQ(r.cool_f, 75);
    CHECK(c.write_comfort(wall, kActivityManual, r.heat_f, r.cool_f, -1, 12000));
    CHECK_EQ(wall.row400a_stored()[28], 72);
    CHECK_EQ(wall.row400a_stored()[29], 75);
    CHECK_EQ(c.verify(wall, 13000), Verify::kVerified);
  }
}

// --- Circulation driving the fan byte ------------------------

TEST(bus_circulation_fan_low_roundtrip) {
  FakeWall wall;
  BusClient c = fresh_client(wall);
  // Window open, byte AUTO, not owned, no call: start.
  CircDecision d = circ_step(true, c.manual_fan(), false, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteLow);
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanLow, 1000));
  d = circ_step(true, c.manual_fan(), false, false, CircAction::kWriteLow, 1);
  CHECK_EQ((int) d.action, (int) CircAction::kClaim);
  CHECK_EQ(wall.row400a_stored()[30], kFanLow);
  CHECK_EQ(c.verify(wall, 2000), Verify::kVerified);
  // Window closed, no call: stop, restore AUTO.
  d = circ_step(false, c.manual_fan(), true, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteAuto);
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanAuto, 12000));
  d = circ_step(false, c.manual_fan(), true, false, CircAction::kWriteAuto, 1);
  CHECK_EQ((int) d.action, (int) CircAction::kRelease);
  CHECK_EQ(wall.row400a_stored()[30], kFanAuto);
  // A refused stop keeps ownership: the wall stays on LOW and
  // the next tick retries the restore instead of dropping it.
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanLow, 22000));
  d = circ_step(false, c.manual_fan(), true, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteAuto);
  CHECK(!c.write_comfort(wall, kActivityManual, -1, -1, kFanAuto, 23000));  // rate limit
  d = circ_step(false, c.manual_fan(), true, false, CircAction::kWriteAuto, 0);
  CHECK(d.stop_refused);
  CHECK_EQ(wall.row400a_stored()[30], kFanLow);
  // After the rate window, the retry restores AUTO.
  CHECK(c.write_comfort(wall, kActivityManual, -1, -1, kFanAuto, 32000));
  CHECK_EQ(wall.row400a_stored()[30], kFanAuto);
}

// --- The wall's store: why RMW must be full-row --------------

TEST(bus_short_write_zero_fills_uncovered_fields) {
  // The wall's store writes every member of the table on every
  // write; a short frame zero-fills what it does not cover
  // (WRITE-4605-SEMANTICS.md §1). A 9-byte 4605 write (rows
  // 0..8, mode byte included) zeroes rows 9..34 — except row
  // 27, the DIR-A hole, which no member owns and no write
  // touches.
  FakeWall wall;
  std::vector<uint8_t> full4605 = row4605();
  std::vector<uint8_t> short_row(full4605.begin(), full4605.begin() + 9);
  short_row[8] = kModeHeat;
  wall.handle(write_frame(kRegSysctrl, short_row));
  CHECK_EQ(wall.write_count(kRegSysctrl), 1u);
  CHECK_EQ(wall.row4605_stored()[8], kModeHeat);
  for (size_t i = 9; i < 35; i++) {
    if (i == 27)
      CHECK_EQ(wall.row4605_stored()[i], row4605()[i]);
    else
      CHECK_EQ(wall.row4605_stored()[i], 0);
  }
  // The same short write on 400A zeroes the uncovered tail.
  std::vector<uint8_t> full400a = row400a();
  std::vector<uint8_t> short400a(full400a.begin(), full400a.begin() + 9);
  wall.handle(write_frame(kRegComfort, short400a));
  for (size_t i = 9; i < 35; i++)
    CHECK_EQ(wall.row400a_stored()[i], 0);
  CHECK_EQ(wall.row400a_stored()[0], row400a()[0]);
}
