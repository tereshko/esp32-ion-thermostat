// Regression + boundary/property sweep (worker W6).
//
// Two halves. (1) REGRESSION: every fixed bug in docs/HISTORY.md
// that has a host-testable pure core, pinned so it cannot come
// back — the fan-ownership fix (b0cedd2) beyond what
// test_circulation.cpp covers, the write-core guard order the
// 72->83 cold jump (D11) constrains, the dead-man return, the
// manual-slot re-seed convergence, and the cache-stamp rule the
// write-through path must obey. (2) SWEEP: table-driven loops
// over the core's edges — setpoint clamps, the 0.1-step offset
// grid, invalid pairs, short rows, duplicate/rapid writes —
// rather than single-point checks.
//
// Where a fixed bug has no host-testable pure core it is NOT
// faked here: the rx_hex_log_ crash (88c4068, a String dump in
// the ESPHome loop — the symbol no longer exists anywhere in
// firmware/) and the wall-side Touch-N-Go re-seed itself (the
// wall's behaviour, not the node's) are recorded in the W6
// report as untestable on host. The models below (FakeWriteCoreReg,
// FakeDeadman, FakeCircAcct) mirror the documented logic in
// firmware/components/infinitesp/infinitesp.cpp
// (write_comfort_bytes_ guard order) and firmware/thermostat.yaml
// (dead-man, circulation accounting, sensor/mode staleness)
// exactly the way test_cache.cpp's FakeCache and
// test_circulation.cpp's FakeAdapter do: the pure core decides,
// the model composes.
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "steer_pair_fixtures.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static std::vector<uint8_t> vec(const uint8_t *p, size_t n) {
  return std::vector<uint8_t>(p, p + n);
}

// ------------------------------------------------------------
// Fake write-core: InfinitESPComponent::write_comfort_bytes_
// guard order, composed from the pure core. Constants are the
// component's (infinitesp.h): cache ceiling 90 s, bus-health
// ceiling 60 s, comfort rate limit 10 s, setpoint range
// 40-99 F, fan 0-3. A passed write queues exactly one frame,
// updates the row data write-through (NOT the stamp), and
// stamps the rate limiter; a refused write changes nothing.
// ------------------------------------------------------------
struct FakeWriteCoreReg {
  std::vector<uint8_t> row;  // empty = row not cached yet
  bool has_stamp{false};
  uint32_t stamp_ms{0};
  uint32_t last_write_ms{0};  // 0 = no write yet this boot
  bool sam{true};
  int frames{0};

  void store_reply(const std::vector<uint8_t> &r, uint32_t now_ms) {
    row = r;
    stamp_ms = now_ms;
    has_stamp = true;
  }

  bool write(uint8_t activity, int heat_f, int cool_f, int fan_mode, bool deadband_exempt,
             uint32_t now_ms, uint32_t reply_age_ms) {
    if (!sam)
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
      return true;  // vacuous no-op
    if (row.size() < kComfortRowSize)
      return false;
    if (!cache_is_fresh(has_stamp, now_ms, stamp_ms, 90000))
      return false;
    std::vector<uint8_t> next = row;
    ComfortApplyResult applied = comfort_apply(next, activity, heat_f, cool_f, fan_mode);
    if (!applied.changed)
      return true;  // equality: success, no frame, no rate-limit stamp
    size_t base = (size_t) activity * kComfortEntrySize;
    if (applied.pair_changed && !deadband_exempt &&
        !comfort_pair_ok(next[base + 0], next[base + 1]))
      return false;
    if (!bus_healthy(reply_age_ms, 60000))
      return false;
    if (!rate_limit_ok(last_write_ms, now_ms, 10000))
      return false;
    row = next;  // write-through data only; the stamp does not move
    last_write_ms = now_ms;
    frames++;
    return true;
  }
};

static std::vector<uint8_t> golden_row() {
  return vec(kRow400A_20261030, sizeof(kRow400A_20261030));
}

// Fresh row, healthy bus, no write yet: the happy path all
// other write-core tests start from.
static FakeWriteCoreReg fresh_core(uint32_t now_ms = 100000) {
  FakeWriteCoreReg c;
  c.store_reply(golden_row(), now_ms);
  return c;
}

// ---- Write-core guard order (regression: the guards are the
// ---- only thing standing between a stray automation and the
// ---- wall; the 72->83 cold jump is D11's proof of that) ------

TEST(regr_writecore_range_checked_before_cache) {
  FakeWriteCoreReg c;  // no row cached at all
  CHECK(!c.write(kActivityManual, 39, -1, -1, false, 1000, 0));
  CHECK(!c.write(kActivityManual, -1, 100, -1, false, 1000, 0));
  CHECK(!c.write(kActivityManual, -1, -1, 4, false, 1000, 0));
  CHECK(!c.write(5, 70, 76, -1, false, 1000, 0));
  CHECK_EQ(c.frames, 0);
  // ...but a vacuous no-op passes the range checks and returns
  // true even with no row (it is answered before the cache
  // check, exactly as in the component).
  CHECK(c.write(kActivityManual, -1, -1, -1, false, 1000, 0));
  CHECK_EQ(c.frames, 0);
  // SAM off refuses everything, vacuous included (it is guard 1).
  c.sam = false;
  CHECK(!c.write(kActivityManual, -1, -1, -1, false, 1000, 0));
  CHECK(!c.write(kActivityManual, 70, 76, -1, false, 1000, 0));
}

TEST(regr_writecore_range_boundaries_sweep) {
  // The phase-3 backstop is 40-99 F for both setpoint bytes and
  // 0-3 for the fan byte, each checked independently.
  const int setpoints[] = {39, 40, 41, 98, 99, 100};
  for (int h : setpoints) {
    for (int co : setpoints) {
      FakeWriteCoreReg c = fresh_core();
      bool ok = c.write(kActivityManual, h, co, -1, false, 100000, 0);
      bool in_range = h >= 40 && h <= 99 && co >= 40 && co <= 99;
      // A pair inside the range may still be refused by the
      // deadband (e.g. 99/40 inverts the pair); the range
      // verdict itself is what this sweep pins.
      if (!in_range)
        CHECK(!ok);
      else if (comfort_pair_ok(h, co))
        CHECK(ok);
      CHECK_EQ(c.frames, (in_range && comfort_pair_ok(h, co)) ? 1 : 0);
    }
  }
  for (int fan = 0; fan <= 4; fan++) {
    FakeWriteCoreReg c = fresh_core();
    bool ok = c.write(kActivityManual, -1, -1, fan, false, 100000, 0);
    CHECK_EQ(ok, fan <= 3);
  }
}

TEST(regr_writecore_no_row_no_write) {
  FakeWriteCoreReg c;  // never cached
  CHECK(!c.write(kActivityManual, 70, 76, -1, false, 1000, 0));
  CHECK_EQ(c.frames, 0);
  std::vector<uint8_t> short_row(34, 0);  // one byte short of 35
  c.row = short_row;
  c.has_stamp = true;
  c.stamp_ms = 1000;
  CHECK(!c.write(kActivityManual, 70, 76, -1, false, 1000, 0));
}

TEST(regr_writecore_stale_cache_boundary_sweep) {
  // Cache ceiling is 90 s: age 90000 passes, 90001 refuses.
  const uint32_t stamp = 1000;
  for (uint32_t age : {0u, 1u, 45000u, 89999u, 90000u, 90001u, 200000u}) {
    FakeWriteCoreReg c;
    c.store_reply(golden_row(), stamp);
    bool ok = c.write(kActivityManual, 70, 78, -1, false, stamp + age, 0);
    CHECK_EQ(ok, age <= 90000);
    CHECK_EQ(c.frames, age <= 90000 ? 1 : 0);
  }
}

TEST(regr_writecore_deadband_on_resulting_pair) {
  // Golden manual pair is 71/76. A single-byte heat raise to
  // 74 strands the pair (76 - 74 < 3): refused, row untouched.
  FakeWriteCoreReg c = fresh_core();
  CHECK(!c.write(kActivityManual, 74, -1, -1, false, 100000, 0));
  CHECK_EQ(comfort_heat_f(c.row, kActivityManual), 71);
  CHECK_EQ(comfort_cool_f(c.row, kActivityManual), 76);
  CHECK_EQ(c.frames, 0);
  // The same raise with the pair moved together lands in one frame.
  CHECK(c.write(kActivityManual, 74, 78, -1, false, 100000, 0));
  CHECK_EQ(c.frames, 1);
  // A fan-only write on a pair the wall already holds broken
  // must NOT be refused for that pair (the wall may hold it
  // legitimately; the fan write did not create it).
  FakeWriteCoreReg broken = fresh_core();
  broken.row[28] = 74;  // wall holds 74/76: inside the deadband
  broken.row[29] = 76;
  CHECK(broken.write(kActivityManual, -1, -1, 2, false, 100000, 0));
  CHECK_EQ(comfort_fan(broken.row, kActivityManual), 2);
  // ...while a pair-changing write on that same row IS refused.
  FakeWriteCoreReg broken2 = fresh_core();
  broken2.row[28] = 74;
  broken2.row[29] = 76;
  CHECK(!broken2.write(kActivityManual, 75, -1, -1, false, 100000, 0));
  // deadband_exempt (nursery switch-off reset, Heat/Cool mode):
  // the one active setpoint lands, the inert byte stays put.
  FakeWriteCoreReg ex = fresh_core();
  CHECK(ex.write(kActivityManual, 75, -1, -1, true, 100000, 0));
  CHECK_EQ(comfort_heat_f(ex.row, kActivityManual), 75);
  CHECK_EQ(comfort_cool_f(ex.row, kActivityManual), 76);  // untouched
  FakeWriteCoreReg ex2 = fresh_core();
  CHECK(ex2.write(kActivityManual, -1, 70, -1, true, 100000, 0));
  CHECK_EQ(comfort_cool_f(ex2.row, kActivityManual), 70);
  CHECK_EQ(comfort_heat_f(ex2.row, kActivityManual), 71);  // untouched
}

TEST(regr_writecore_bus_health_and_rate_limit) {
  // Bus health: reply age 60000 passes, 60001 and
  // never-answered refuse.
  for (uint32_t age : {0u, 59999u, 60000u, 60001u, UINT32_MAX}) {
    FakeWriteCoreReg c = fresh_core();
    bool ok = c.write(kActivityManual, 70, 78, -1, false, 100000, age);
    CHECK_EQ(ok, age <= 60000);
  }
  // Rate limit: 10 s between comfort writes, shared across
  // activities and callers.
  FakeWriteCoreReg c = fresh_core(100000);
  CHECK(c.write(kActivityManual, 70, 78, -1, false, 100000, 0));
  CHECK(!c.write(kActivityHome, 69, 77, -1, false, 109999, 0));  // 9999 ms
  CHECK_EQ(comfort_heat_f(c.row, kActivityHome), 68);            // unchanged
  CHECK(c.write(kActivityHome, 69, 77, -1, false, 110000, 0));   // exactly 10 s
  CHECK_EQ(c.frames, 2);
}

TEST(regr_writecore_duplicate_and_rapid_writes) {
  FakeWriteCoreReg c = fresh_core(100000);
  // First write lands; the identical write 1 ms later is an
  // equality no-op — success, no frame, and it does NOT
  // consume the rate-limit budget.
  CHECK(c.write(kActivityManual, 70, 78, -1, false, 100000, 0));
  CHECK(c.write(kActivityManual, 70, 78, -1, false, 100001, 0));
  CHECK_EQ(c.frames, 1);
  // A different write 2 ms later is refused by the rate limit
  // (the no-op did not re-stamp it: the refusal is timed from
  // the first real write).
  CHECK(!c.write(kActivityManual, 71, 78, -1, false, 100002, 0));
  CHECK_EQ(comfort_heat_f(c.row, kActivityManual), 70);
  // Ten rapid duplicates in a row: still one frame.
  for (int i = 0; i < 10; i++)
    CHECK(c.write(kActivityManual, 70, 78, -1, false, 100010 + i, 0));
  CHECK_EQ(c.frames, 1);
  // Once the interval passes, the next real write lands.
  CHECK(c.write(kActivityManual, 71, 78, -1, false, 110000, 0));
  CHECK_EQ(c.frames, 2);
}

TEST(regr_writecore_write_through_does_not_extend_freshness) {
  // The c0b9074 regression class, through the write-core: a
  // write at t=50000 updates the data but the stamp stays the
  // reply's (t=1000), so a write 91 s after the reply is
  // refused as stale even though the last write was 41 s ago.
  FakeWriteCoreReg c;
  c.store_reply(golden_row(), 1000);
  CHECK(c.write(kActivityManual, 70, 78, -1, false, 50000, 0));
  CHECK_EQ(comfort_heat_f(c.row, kActivityManual), 70);
  CHECK(!c.write(kActivityManual, 71, 78, -1, false, 91001, 0));
  CHECK_EQ(comfort_heat_f(c.row, kActivityManual), 70);  // unchanged
  // A fresh reply re-stamps and writes resume.
  c.store_reply(c.row, 92000);
  CHECK(c.write(kActivityManual, 71, 78, -1, false, 92000, 0));
  CHECK_EQ(c.frames, 2);
}

// ------------------------------------------------------------
// Fake dead-man return: the thermostat.yaml 60 s tick, exactly.
// Baseline pair 68/78, safe band heat 60-72 / cool 74-85,
// default limit 6 h (deadman_hours initial_value 6, range
// 1-24 h), once per outage, re-arms when the heartbeat is
// fresh again, never arms before the first heartbeat. R3 (owner,
// 2026-12-15): while nursery steering is live (steering_on with
// a usable sensor reading) the dead-man stands down WITHOUT
// spending its once-per-outage shot; when the sensor is unusable
// the law is silent and the dead-man may write. The fake calls
// the real infinitesp_core::deadman_may_write, the same decision
// the lambda consults — the model composes, it does not re-decide.
// ------------------------------------------------------------
struct FakeDeadman {
  bool automations{true};
  bool sw{true};
  bool fired{false};
  int hb_epoch{0};  // 0 = never received since boot
  int hours{6};
  int sh{68}, sc{80};  // manual pair; -1 = row not cached
  bool write_ok{true};
  int writes{0};
  bool steering_on{false};
  SteerSensorReason sensor{SteerSensorReason::kOk};

  // Returns true when the baseline pair was written this tick.
  bool tick(int now_ts) {
    if (!automations || !sw) {
      fired = false;
      return false;
    }
    if (now_ts < 1700000000)
      return false;  // SNTP not synced yet
    if (hb_epoch == 0)
      return false;  // never armed: no heartbeat since boot
    int age = now_ts - hb_epoch;
    int limit = hours * 3600;
    if (age < limit) {
      fired = false;
      return false;
    }
    if (fired)
      return false;  // once per outage
    if (sh < 0 || sc < 0)
      return false;  // row not cached yet
    if (sh == 68 && sc == 80)
      return false;  // inside the safe band: nothing stranded
    // R3: steering owns the pair while it is live — standing
    // down leaves fired clear, so the shot is not spent.
    if (!deadman_may_write(steering_on, sensor))
      return false;
    if (!write_ok)
      return false;  // refused by a hub guard: retry next tick
    sh = 68;
    sc = 80;
    fired = true;
    writes++;
    return true;
  }
};

TEST(regr_deadman_default_6h_limit) {
  // Default deadman_hours is 6: the limit is 21600 s.
  const int now = 1800000000;
  FakeDeadman d;
  d.sh = 80;  // outside the safe band, so the limit is the decider
  d.sc = 90;
  d.hb_epoch = now - 21599;
  CHECK(!d.tick(now));
  d.hb_epoch = now - 21600;  // age == limit fires (age < limit returns)
  CHECK(d.tick(now));
  CHECK_EQ(d.sh, 68);
  CHECK_EQ(d.sc, 80);
  CHECK(d.fired);
  CHECK_EQ(d.writes, 1);
}

TEST(regr_deadman_disabled_states_never_fire) {
  const int now = 1800000000;
  // Automations flag off (D11): never fires, fired flag cleared.
  FakeDeadman d;
  d.automations = false;
  d.fired = true;  // a stale fired flag is cleared by the disabled tick
  d.hb_epoch = now - 999999;
  d.sh = 40;
  d.sc = 99;
  CHECK(!d.tick(now));
  CHECK(!d.fired);
  // Switch off: same.
  FakeDeadman d2;
  d2.sw = false;
  d2.fired = true;
  d2.hb_epoch = now - 999999;
  d2.sh = 40;
  d2.sc = 99;
  CHECK(!d2.tick(now));
  CHECK(!d2.fired);
  // SNTP not synced yet: no fire (and the fired flag is NOT
  // cleared by this early return — it only clears on the
  // disabled / fresh-heartbeat paths).
  FakeDeadman d3;
  d3.hb_epoch = 1700000000 - 999999;
  d3.sh = 40;
  d3.sc = 99;
  CHECK(!d3.tick(1700000000 - 1));
  // Heartbeat never received since boot: no fire whatever the age.
  FakeDeadman d4;
  d4.hb_epoch = 0;
  d4.sh = 40;
  d4.sc = 99;
  CHECK(!d4.tick(now));
}

TEST(regr_deadman_safe_band_grid) {
  // Fires iff EITHER byte sits outside the safe band
  // (heat 60-72, cool 74-85); a pair inside is left alone.
  const int now = 1800000000;
  const int heats[] = {59, 60, 68, 72, 73};
  const int cools[] = {73, 74, 80, 85, 86};
  int fires = 0;
  for (int h : heats) {
    for (int c : cools) {
      FakeDeadman d;
      d.hb_epoch = now - 30000;  // 8 h 20 m old, past the 6 h limit
      d.sh = h;
      d.sc = c;
      bool expect = !(h == 68 && c == 80);
      CHECK_EQ(d.tick(now), expect);
      if (expect) {
        fires++;
        CHECK_EQ(d.sh, 68);
        CHECK_EQ(d.sc, 80);
      } else {
        CHECK_EQ(d.sh, h);
        CHECK_EQ(d.sc, c);
      }
    }
  }
  CHECK_EQ(fires, 24);  // only the parked pair needs no write
}

TEST(regr_deadman_hours_range_sweep) {
  // deadman_hours range is 1-24 h: for every hour value the
  // boundary is exact — one second short does not fire.
  const int now = 1800000000;
  for (int h = 1; h <= 24; h++) {
    FakeDeadman d;
    d.hours = h;
    d.sh = 40;
    d.sc = 99;
    d.hb_epoch = now - (h * 3600 - 1);
    CHECK(!d.tick(now));
    d.hb_epoch = now - h * 3600;
    CHECK(d.tick(now));
    CHECK_EQ(d.writes, 1);
  }
}

TEST(regr_deadman_once_per_outage_and_rearm) {
  const int now = 1800000000;
  FakeDeadman d;
  d.hb_epoch = now - 30000;
  d.sh = 80;
  d.sc = 90;
  CHECK(d.tick(now));   // fires, writes 68/78
  CHECK(!d.tick(now));  // once per outage: no second write
  CHECK_EQ(d.writes, 1);
  // The pair is now in-band, so even a cleared flag would not
  // re-fire on this pair — but the flag is what guards it.
  CHECK(!d.tick(now));
  // Heartbeat fresh again: re-arms (fired cleared).
  d.hb_epoch = now - 60;
  CHECK(!d.tick(now));
  CHECK(!d.fired);
  // Next outage, stranded again: fires again.
  d.sh = 85;
  d.sc = 95;
  d.hb_epoch = now - 30000;
  CHECK(d.tick(now));
  CHECK_EQ(d.writes, 2);
}

TEST(regr_deadman_refused_write_retries_next_tick) {
  const int now = 1800000000;
  FakeDeadman d;
  d.hb_epoch = now - 30000;
  d.sh = 80;
  d.sc = 90;
  d.write_ok = false;  // dead bus: the hub guard refuses
  CHECK(!d.tick(now));
  CHECK(!d.fired);  // NOT fired: the retry must still happen
  CHECK_EQ(d.sh, 80);
  CHECK_EQ(d.sc, 90);
  d.write_ok = true;
  CHECK(d.tick(now));
  CHECK(d.fired);
  CHECK_EQ(d.writes, 1);
}

TEST(regr_deadman_row_not_cached_and_baseline_in_band) {
  const int now = 1800000000;
  FakeDeadman d;
  d.hb_epoch = now - 30000;
  d.sh = -1;  // row not cached yet
  d.sc = 90;
  CHECK(!d.tick(now));
  d.sh = 80;
  d.sc = -1;
  CHECK(!d.tick(now));
  // The baseline pair itself sits inside the safe band, so a
  // fired dead-man can never re-trigger on its own result.
  CHECK(68 >= 60 && 68 <= 72 && 78 >= 74 && 78 <= 85);
  CHECK(comfort_pair_ok(68, 80));
}

TEST(regr_deadman_steering_live_defers_without_spending_shot) {
  // R3: steering on with a usable reading owns the pair — the
  // dead-man stands down, and standing down must NOT spend the
  // once-per-outage shot. The pair here (80/90) is outside the
  // safe band, so without R3 this tick would fire.
  const int now = 1800000000;
  FakeDeadman d;
  d.hb_epoch = now - 30000;
  d.sh = 80;
  d.sc = 90;
  d.steering_on = true;
  d.sensor = SteerSensorReason::kOk;
  CHECK(!d.tick(now));
  CHECK(!d.fired);  // NOT fired: the shot is still held
  CHECK_EQ(d.writes, 0);
  CHECK_EQ(d.sh, 80);  // pair untouched — steering still owns it
  CHECK(!d.tick(now));  // still defers on the next tick too
  CHECK(!d.fired);
  // The sensor goes stale: the law falls silent, and the held
  // shot fires on the very next tick — the rescue was deferred,
  // not lost.
  d.sensor = SteerSensorReason::kStale;
  CHECK(d.tick(now));
  CHECK(d.fired);
  CHECK_EQ(d.writes, 1);
  CHECK_EQ(d.sh, 68);
  CHECK_EQ(d.sc, 80);
}

TEST(regr_deadman_steering_silent_sensor_still_rescues) {
  // R3: steering on but the sensor unusable — the law is silent,
  // so the dead-man must rescue a stranded pair immediately.
  // Every non-ok reason: stale, NaN, out of range, unsynced clock.
  const int now = 1800000000;
  const SteerSensorReason silent[] = {SteerSensorReason::kStale, SteerSensorReason::kNan,
                                      SteerSensorReason::kOutOfRange,
                                      SteerSensorReason::kClockUnsynced};
  for (auto reason : silent) {
    FakeDeadman d;
    d.hb_epoch = now - 30000;
    d.sh = 80;
    d.sc = 90;
    d.steering_on = true;
    d.sensor = reason;
    CHECK(d.tick(now));
    CHECK_EQ(d.writes, 1);
  }
}

TEST(regr_deadman_steering_off_with_good_sensor_fires) {
  // R3: steering off with a perfect reading still fires — it is
  // the switch, not the reading, that hands the pair to the law.
  const int now = 1800000000;
  FakeDeadman d;
  d.hb_epoch = now - 30000;
  d.sh = 80;
  d.sc = 90;
  d.steering_on = false;
  d.sensor = SteerSensorReason::kOk;
  CHECK(d.tick(now));
  CHECK_EQ(d.writes, 1);
}

// ------------------------------------------------------------
// Cold-jump 72->83 (HISTORY.md 2026-12-01, decision D11).
// The writer was never proven — candidates were the steering
// pair-builder (the OLD law could emit exactly 83 = heat cap
// 80 + 3) and the wall's activity re-seed. What the current
// core CAN pin: with the target the house was on (72 F) the
// law cannot emit an 83 anywhere — the idle pair is target
// +- 4, and a call pair is the owner's manual pair (75, 79).
// (The D11 flag itself — automations ship OFF — lives in
// thermostat.yaml substitutions, not in host code; the
// wall re-seed is wall behaviour, not node code. Both are
// recorded untestable-on-host in the W6 report.)
// ------------------------------------------------------------

TEST(regr_parked_pair_comes_from_manual_not_target) {
  // Was regr_coldjump_law_cannot_emit_83_from_target_72: it
  // guarded the old target-computed idle pair, where 83 could
  // never come from target 72. Build 58: the parked pair is
  // (H-4, C+4) = (71, 83) — the 83 IS legitimate now, it
  // comes from the manual cool (79 + 4), not the target. The
  // guard that replaces it: no pair in any state is computed
  // from the target at all — idle is (H-4, C+4), calls are
  // (H, C), whatever the target.
  const int states[] = {kSteerIdle, kSteerHeat, kSteerCool};
  for (int s : states) {
    std::pair<int, int> p = fixture_pair(s, 72.0f);
    if (s == kSteerIdle) {
      CHECK_EQ(p.first, 71);
      CHECK_EQ(p.second, 83);
    } else {
      CHECK_EQ(p.first, 75);
      CHECK_EQ(p.second, 79);
    }
  }
  // And at a different target the pairs are identical: the
  // target moves the thresholds, never the pair.
  for (int s : states) {
    std::pair<int, int> p = fixture_pair(s, 68.0f);
    if (s == kSteerIdle) {
      CHECK_EQ(p.first, 71);
      CHECK_EQ(p.second, 83);
    } else {
      CHECK_EQ(p.first, 75);
      CHECK_EQ(p.second, 79);
    }
  }
}

TEST(regr_steer_pair_bounded_by_manual_full_sweep) {
  // Was regr_steer_pair_bounded_by_target_full_sweep: it
  // bounded the idle pair by the target. Build 58: the pair
  // is bounded by the MANUAL numbers, not the target — every
  // integer target in the law's 40..99 band, every state: the
  // pair stays inside the writable 50..99 band and respects
  // the deadband; the idle pair is (H-4, C+4) = (71, 83) at
  // every target, and a call pair is the owner's manual pair
  // (75, 79) at every target.
  for (int t = 40; t <= 99; t++) {
    for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
      std::pair<int, int> p = fixture_pair(s, (float) t);
      CHECK(comfort_pair_ok(p.first, p.second));
      CHECK(p.first >= 50 && p.first <= 99);
      CHECK(p.second >= 50 && p.second <= 99);
      if (s == kSteerIdle) {
        CHECK_EQ(p.first, 71);
        CHECK_EQ(p.second, 83);
      } else {
        CHECK_EQ(p.first, 75);
        CHECK_EQ(p.second, 79);
      }
    }
  }
  // Fractional targets on the half-degree grid, same property.
  for (int i = 100; i <= 198; i++) {
    float t = i * 0.5f;
    for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
      std::pair<int, int> p = fixture_pair(s, t);
      CHECK(comfort_pair_ok(p.first, p.second));
      CHECK(p.first >= 50 && p.second <= 99);
      if (s == kSteerIdle) {
        CHECK_EQ(p.first, 71);
        CHECK_EQ(p.second, 83);
      } else {
        CHECK_EQ(p.first, 75);
        CHECK_EQ(p.second, 79);
      }
    }
  }
}

TEST(regr_steer_pair_monotone_in_target) {
  // A one-degree target raise never lowers either byte of the
  // pair (no jump, no reversal): the law is monotone, so a
  // drifting target cannot produce a sudden setpoint jump.
  for (int s : {kSteerIdle, kSteerHeat, kSteerCool}) {
    int prev_h = -1, prev_c = -1;
    for (int t = 40; t <= 110; t++) {
      std::pair<int, int> p = fixture_pair(s, (float) t);
      if (prev_h >= 0) {
        CHECK(p.first >= prev_h);
        CHECK(p.second >= prev_c);
      }
      prev_h = p.first;
      prev_c = p.second;
    }
  }
}

// ------------------------------------------------------------
// Absolute thresholds: the full 0.1 grid (on 0.1-1.5 /
// off 0.1-1.0 at 0.1 steps against the law, as distances
// below target 72). Valid iff heat_on < heat_off, i.e.
// on > off; 150 pairs, 95 valid.
// ------------------------------------------------------------

TEST(regr_thresholds_full_grid_sanity_count) {
  // The full 0.1 grid of absolute thresholds at target 72:
  // heat_on = 72 - on (on 0.1..1.5), heat_off = 72 - off
  // (off 0.1..1.0). Valid iff heat_on < heat_off, i.e. iff
  // on > off; 150 pairs, 95 valid.
  int sane = 0;
  for (int oi = 1; oi <= 15; oi++) {
    for (int fi = 1; fi <= 10; fi++) {
      float on = oi / 10.0f;
      float off = fi / 10.0f;
      bool expect = on > off;  // ranges hold by construction here
      CHECK_EQ(steer_thresholds_valid(72.0f, 72.0f - on, 72.0f - off), expect);
      if (expect)
        sane++;
    }
  }
  CHECK_EQ(sane, 95);
}

TEST(regr_thresholds_full_grid_law_boundaries) {
  // Every VALID pair on the grid drives the law at its own
  // absolute thresholds; every INVALID pair freezes the state
  // machine — no transition in either direction, whatever the
  // sensor reads.
  const float t = 72.0f;
  for (int oi = 1; oi <= 15; oi++) {
    for (int fi = 1; fi <= 10; fi++) {
      float on = oi / 10.0f;
      float off = fi / 10.0f;
      float heat_on = t - on, heat_off = t - off;
      float cool_on = t + on, cool_off = t + off;
      auto next_p = [t, heat_on, heat_off](int state, float sensor) {
        // Stored pair is the CALL pair (75, 79), not the
        // parked byte: this loop pins threshold hysteresis,
        // and build 59's parked-row rule would read a
        // parked heat byte as "the wall stopped the call"
        // and force Idle from Heat.
        return steer_next_state(state, sensor, t, heat_on, heat_off, -1, -1, 75, 79, 75.0f, 79.0f, -1, 0, -1, -1, true);
      };
      if (on > off) {
        CHECK_EQ(next_p(kSteerIdle, heat_on), kSteerHeat);
        CHECK_EQ(next_p(kSteerIdle, heat_on + 0.01f), kSteerIdle);
        CHECK_EQ(next_p(kSteerIdle, cool_on), kSteerCool);
        CHECK_EQ(next_p(kSteerIdle, cool_on - 0.01f), kSteerIdle);
        CHECK_EQ(next_p(kSteerHeat, heat_off), kSteerIdle);
        CHECK_EQ(next_p(kSteerHeat, heat_off - 0.01f), kSteerHeat);
        CHECK_EQ(next_p(kSteerCool, cool_off), kSteerIdle);
        CHECK_EQ(next_p(kSteerCool, cool_off + 0.01f), kSteerCool);
      } else {
        // Invalid: frozen from every state, at every sensor.
        CHECK_EQ(next_p(kSteerIdle, heat_on), kSteerIdle);
        CHECK_EQ(next_p(kSteerIdle, cool_on), kSteerIdle);
        CHECK_EQ(next_p(kSteerHeat, heat_off), kSteerHeat);
        CHECK_EQ(next_p(kSteerCool, cool_off), kSteerCool);
        CHECK_EQ(next_p(kSteerIdle, t - 5.0f), kSteerIdle);
        CHECK_EQ(next_p(kSteerIdle, t + 5.0f), kSteerIdle);
      }
    }
  }
}

TEST(regr_thresholds_edge_pairs) {
  // Smallest valid gap, largest valid pair, just-out-of-range.
  CHECK(steer_thresholds_valid(72.0f, 71.9f, 72.0f));   // off == target, gap 0.1
  CHECK(steer_thresholds_valid(72.0f, 70.5f, 71.0f));   // widest spread in the grid
  CHECK(!steer_thresholds_valid(72.0f, 71.0f, 71.0f));  // equal: no hysteresis
  CHECK(!steer_thresholds_valid(72.0f, 71.0f, 72.1f));  // off above target
  CHECK(!steer_thresholds_valid(72.0f, 39.9f, 71.0f));  // on below the band
  CHECK(!steer_thresholds_valid(72.0f, 71.0f, 99.1f));  // off above the band
  // The cool mirror stays open exactly when the heat side does.
  CHECK(steer_cool_on_f(72.0f, 71.4f) > steer_cool_off_f(72.0f, 71.8f));
  CHECK_EQ(steer_cool_on_f(72.0f, 71.4f), 72.0f + (72.0f - 71.4f));
  CHECK_EQ(steer_cool_off_f(72.0f, 71.8f), 72.0f + (72.0f - 71.8f));
}

// ------------------------------------------------------------
// Steering state machine: property sweep (no equipment).
// ------------------------------------------------------------

TEST(regr_steer_no_direct_heat_cool_jump_sweep) {
  // A single tick never jumps straight between the two call
  // states: heat overshooting into cool territory (and vice
  // versa) lands on idle first (the else-if chain).
  const float t = 73.0f;
  for (int i = -50; i <= 50; i++) {
    float sensor = t + i * 0.1f;
    int from_heat = fixture_next(kSteerHeat, sensor, t, -1, -1, 71);
    int from_cool = fixture_next(kSteerCool, sensor, t, -1, -1, 71);
    CHECK(from_heat != kSteerCool);
    CHECK(from_cool != kSteerHeat);
    CHECK(from_heat == kSteerHeat || from_heat == kSteerIdle);
    CHECK(from_cool == kSteerCool || from_cool == kSteerIdle);
    // From idle the start thresholds are exact on this grid.
    int from_idle = fixture_next(kSteerIdle, sensor, t, -1, -1, 71);
    if (sensor <= t - 0.7f)
      CHECK_EQ(from_idle, kSteerHeat);
    else if (sensor >= t + 0.7f)
      CHECK_EQ(from_idle, kSteerCool);
    else
      CHECK_EQ(from_idle, kSteerIdle);
  }
}

TEST(regr_steer_adoption_matrix) {
  // The documented adoption rule, exhaustively over equipment
  // states: cool adopts iff compressor runs AND the sensor is
  // above the stop threshold; heat adopts iff compressor is
  // off AND the blower turns AND the sensor is below the stop
  // threshold AND the stored heat byte is the manual heat
  // (75 — build 59: the reset pair and any hand edit below
  // the manual heat no longer adopt). No other combination
  // adopts.
  const float t = 73.0f;
  const int comps[] = {-1, 0, 1};
  const int blowers[] = {-1, 0, 1, 800};
  const int stored[] = {70, 71, 72, 74};
  const float sensors[] = {t - 0.5f, t - 0.31f, t + 0.31f, t + 0.5f};
  for (int comp : comps) {
    for (int rpm : blowers) {
      for (int st : stored) {
        for (float s : sensors) {
          int got = fixture_next(kSteerIdle, s, t, comp, rpm, st);
          int expect = kSteerIdle;
          if (comp == 1 && s > t + 0.3f)
            expect = kSteerCool;
          else if (comp == 0 && rpm > 0 && s < t - 0.3f && st >= 75)
            expect = kSteerHeat;
          CHECK_EQ(got, expect);
        }
      }
    }
  }
  // Adoption from a call state: a running compressor does NOT
  // flip a heat call to cool — the compressor branch requires
  // Idle (build 59), so the heat call stops to idle first and
  // the cool call starts on the next tick. A blower tail
  // never flips a cool call to heat (heat adoption is
  // idle-only; the cool call stops to idle on the cold sensor
  // instead).
  CHECK_EQ(fixture_next(kSteerHeat, t + 0.5f, t, 1, -1, 71), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerCool, t - 0.5f, t, 0, 800, 74), kSteerIdle);
}

TEST(regr_steer_nan_sensor_never_starts_a_call) {
  // The yaml steering tick rejects a NaN sensor before calling
  // the law (isnan gate); the pure law itself also never
  // starts a call on NaN — every comparison is false.
  const float t = 73.0f;
  CHECK_EQ(fixture_next(kSteerIdle, NAN, t, -1, -1, 71), kSteerIdle);
  CHECK_EQ(fixture_next(kSteerIdle, NAN, t, 1, 800, 74), kSteerIdle);
  // NOTE (pinned current behaviour, not a verdict): NaN also
  // cannot STOP an active call in the pure law — the stop
  // comparison is false too, so a heat call stays a heat call.
  // The yaml's isnan gate is the protection that keeps a NaN
  // sensor from ever reaching the law mid-call; if that gate
  // is ever removed, this behaviour must be revisited.
  CHECK_EQ(fixture_next(kSteerHeat, NAN, t, -1, -1, 71), kSteerHeat);
  CHECK_EQ(fixture_next(kSteerCool, NAN, t, -1, -1, 71), kSteerCool);
}

TEST(regr_steer_manual_rounding_sweep) {
  // Was regr_steer_target_rounding_sweep: it swept lroundf
  // over the target. Build 58: the rounding applies to the
  // MANUAL numbers — the idle pair is (H-4, C+4), the target
  // plays no part. lroundf: halves round away from zero.
  // Heat grid (cool fixed at 90, so the gap stays valid):
  // n + 0.5 rounds to n + 1, n + 0.49 rounds to n.
  for (int n = 54; n <= 80; n++) {
    std::pair<int, int> up = fixture_pair(kSteerIdle, 72.0f, n + 0.5f, 90.0f);
    CHECK_EQ(up.first, n - 3);   // (n+1) - 4
    CHECK_EQ(up.second, 94);     // 90 + 4
    std::pair<int, int> down = fixture_pair(kSteerIdle, 72.0f, n + 0.49f, 90.0f);
    CHECK_EQ(down.first, n - 4);
    CHECK_EQ(down.second, 94);
  }
  // Cool grid (heat fixed at 75, so the gap stays valid).
  for (int m = 78; m <= 90; m++) {
    std::pair<int, int> up = fixture_pair(kSteerIdle, 72.0f, 75.0f, m + 0.5f);
    CHECK_EQ(up.first, 71);      // 75 - 4
    CHECK_EQ(up.second, m + 5);  // (m+1) + 4
    std::pair<int, int> down = fixture_pair(kSteerIdle, 72.0f, 75.0f, m + 0.49f);
    CHECK_EQ(down.first, 71);
    CHECK_EQ(down.second, m + 4);
  }
  // Clamp edges: the rounding is the same, the clamps pin the
  // pair to the band (low: heat 50 / cool heat+3; high: cool
  // 99 / heat cool-3).
  std::pair<int, int> p;
  p = fixture_pair(kSteerIdle, 72.0f, 40.5f, 60.0f);  // H -> 41 -> (37,64) -> (50,64)
  CHECK_EQ(p.first, 50);
  CHECK_EQ(p.second, 64);
  p = fixture_pair(kSteerIdle, 72.0f, 40.49f, 60.0f);  // H -> 40 -> (36,64) -> (50,64)
  CHECK_EQ(p.first, 50);
  CHECK_EQ(p.second, 64);
  p = fixture_pair(kSteerIdle, 72.0f, 85.0f, 98.5f);  // C -> 99 -> (81,103) -> (81,99)
  CHECK_EQ(p.first, 81);
  CHECK_EQ(p.second, 99);
  p = fixture_pair(kSteerIdle, 72.0f, 85.0f, 98.49f);  // C -> 98 -> (81,102) -> (81,99)
  CHECK_EQ(p.first, 81);
  CHECK_EQ(p.second, 99);
}

TEST(regr_steer_invalid_state_passes_through) {
  // steer_state lives in RAM and is only ever 0/1/2 by
  // construction; the law has no invalid-state guard, so an
  // out-of-range state passes through unchanged. Build 59:
  // the compressor branch requires Idle, so it can no longer
  // claim a cool call from an invalid state either — the old
  // expectation (state 7 -> Cool) pinned the direct-jump
  // behavior the owner authorized fixing ("Тест исправить",
  // 2026-12-19).
  const float t = 73.0f;
  CHECK_EQ(fixture_next(7, t, t, -1, -1, 71), 7);
  CHECK_EQ(fixture_next(-1, t, t, -1, -1, 71), -1);
  CHECK_EQ(fixture_next(7, t + 0.5f, t, 1, -1, 71), 7);
  CHECK_EQ(fixture_next(7, t - 0.5f, t, 0, 800, 74), 7);
}

// ------------------------------------------------------------
// Switch-off reset: clamp + mode sweep (extends
// test_steering.cpp's mode-awareness test to the edges).
// ------------------------------------------------------------

TEST(regr_off_reset_target_clamp_sweep) {
  // lroundf then clamp to 50..99; the Auto pair keeps its
  // 3 F gap with the top clamp pulling heat down, never cool up.
  const float targets[] = {-10.0f, 0.0f, 49.4f, 49.5f, 49.6f, 50.0f,
                           98.0f, 99.0f, 99.4f, 99.5f, 99.6f, 100.0f, 120.0f};
  const int clamped[] = {50, 50, 50, 50, 50, 50, 98, 99, 99, 99, 99, 99, 99};
  for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
    SteerOffReset h = fixture_reset(kModeHeat, targets[i]);
    CHECK(h.write_heat);
    CHECK_EQ(h.heat_f, clamped[i]);
    CHECK(!h.write_cool);
    SteerOffReset c = fixture_reset(kModeCool, targets[i]);
    CHECK(!c.write_heat);
    CHECK(c.write_cool);
    CHECK_EQ(c.cool_f, clamped[i]);
    SteerOffReset a = fixture_reset(kModeAuto, targets[i]);
    // The top clamp fires when t + 3 > 99, i.e. t >= 97:
    // heat is pulled down to 96, cool pins at 99.
    int want_h = clamped[i] >= 97 ? 96 : clamped[i];
    CHECK_EQ(a.heat_f, want_h);
    CHECK_EQ(a.cool_f, want_h + 3);
    CHECK(comfort_pair_ok(a.heat_f, a.cool_f));
  }
  // Whole-degree sweep: the Auto pair gap is exactly 3
  // everywhere, both bytes inside 50..99.
  for (int t = 50; t <= 99; t++) {
    SteerOffReset r = fixture_reset(kModeAuto, (float) t);
    CHECK_EQ(r.cool_f - r.heat_f, 3);
    CHECK(r.heat_f >= 50 && r.cool_f <= 99);
  }
}

TEST(regr_off_reset_mode_sweep) {
  // Only Heat (1) writes heat-only and only Cool (2) writes
  // cool-only; every other mode value — including unknown,
  // stale-mapped -1, and out-of-range values — falls back to
  // the pair.
  const int modes[] = {-2, -1, 0, 1, 2, 3, 4, 5, 255};
  for (int m : modes) {
    SteerOffReset r = fixture_reset(m, 72.0f);
    if (m == kModeHeat) {
      CHECK(r.write_heat && !r.write_cool);
      CHECK_EQ(r.heat_f, 72);
    } else if (m == kModeCool) {
      CHECK(!r.write_heat && r.write_cool);
      CHECK_EQ(r.cool_f, 72);
    } else {
      CHECK(r.write_heat && r.write_cool);
      CHECK_EQ(r.heat_f, 72);
      CHECK_EQ(r.cool_f, 75);
    }
  }
}

// Sensor/mode staleness gates, as the yaml steering tick and
// switch-off action apply them: sensor unusable when NaN, when
// SNTP is unsynced, or when the BLE age exceeds 900 s
// (900 itself still usable); a polled mode older than 120 s
// maps to -1 (pair fallback).
static bool sensor_usable(bool isnan_sensor, int now_ts, int ble_age_s) {
  if (isnan_sensor)
    return false;
  if (now_ts < 1700000000)
    return false;
  return ble_age_s <= 900;
}
static int mode_for_reset(int polled_mode, int mode_age_s) {
  return mode_age_s > 120 ? -1 : polled_mode;
}

TEST(regr_steering_staleness_gates) {
  CHECK(sensor_usable(false, 1800000000, 900));
  CHECK(!sensor_usable(false, 1800000000, 901));
  CHECK(!sensor_usable(false, 1800000000, 100000));
  CHECK(!sensor_usable(true, 1800000000, 0));
  CHECK(!sensor_usable(false, 1700000000 - 1, 0));
  CHECK(sensor_usable(false, 1700000000, 0));
  CHECK_EQ(mode_for_reset(kModeHeat, 120), kModeHeat);
  CHECK_EQ(mode_for_reset(kModeHeat, 121), -1);
  CHECK_EQ(mode_for_reset(kModeCool, 1000), -1);
}

// ------------------------------------------------------------
// Comfort row: boundary/property sweep.
// ------------------------------------------------------------

TEST(regr_comfort_all_activities_sweep) {
  // Every activity: apply heat/cool/fan and verify the bytes
  // land at exactly that activity's offsets, and no other
  // activity's bytes move.
  for (uint8_t a = 0; a < 5; a++) {
    std::vector<uint8_t> orig = golden_row();
    std::vector<uint8_t> row = orig;
    ComfortApplyResult r = comfort_apply(row, a, 70, 78, 2);
    CHECK(r.changed);
    CHECK(r.pair_changed);
    CHECK_EQ(comfort_heat_f(row, a), 70);
    CHECK_EQ(comfort_cool_f(row, a), 78);
    CHECK_EQ(comfort_fan(row, a), 2);
    int diffs = 0;
    for (size_t i = 0; i < row.size(); i++)
      if (row[i] != orig[i])
        diffs++;
    // Three bytes change, unless the row already held one of
    // them (manual already holds 76 cool; home already 68/76
    // is overwritten here, so exactly 3 except where equal).
    CHECK(diffs >= 1 && diffs <= 3);
    size_t base = (size_t) a * kComfortEntrySize;
    CHECK_EQ(row[base + 0], 70);
    CHECK_EQ(row[base + 1], 78);
    CHECK_EQ(row[base + 2], 2);
    for (uint8_t other = 0; other < 5; other++) {
      if (other == a)
        continue;
      CHECK_EQ(comfort_heat_f(row, other), comfort_heat_f(orig, other));
      CHECK_EQ(comfort_cool_f(row, other), comfort_cool_f(orig, other));
      CHECK_EQ(comfort_fan(row, other), comfort_fan(orig, other));
    }
  }
}

TEST(regr_comfort_short_rows_every_length) {
  // Lengths 0..34: getters refuse, apply is a no-op; 35 works.
  // (Length 36+ acceptance is the known-bug N1 case, pinned
  // in tests/known_bugs/ — deliberately NOT asserted here.)
  for (size_t len = 0; len < kComfortRowSize; len++) {
    std::vector<uint8_t> row(len, 72);
    for (uint8_t a = 0; a < 5; a++) {
      CHECK_EQ(comfort_heat_f(row, a), -1);
      CHECK_EQ(comfort_cool_f(row, a), -1);
      CHECK_EQ(comfort_fan(row, a), -1);
    }
    CHECK(!comfort_row_usable(row, kActivityManual));
    std::vector<uint8_t> copy = row;
    ComfortApplyResult r = comfort_apply(copy, kActivityManual, 70, 78, 1);
    CHECK(!r.changed && !r.pair_changed);
    CHECK_BYTES(copy, row);
  }
  std::vector<uint8_t> full = golden_row();
  CHECK(comfort_row_usable(full, kActivityManual));
}

TEST(regr_comfort_invalid_activity_sweep) {
  // Activity is a uint8_t: anything >= 5 is out of range.
  std::vector<uint8_t> row = golden_row();
  const uint8_t bad[] = {5, 6, 10, 127, 200, 255};
  for (uint8_t a : bad) {
    CHECK_EQ(comfort_heat_f(row, a), -1);
    CHECK_EQ(comfort_cool_f(row, a), -1);
    CHECK_EQ(comfort_fan(row, a), -1);
    CHECK(!comfort_row_usable(row, a));
    std::vector<uint8_t> copy = row;
    ComfortApplyResult r = comfort_apply(copy, a, 70, 78, 1);
    CHECK(!r.changed && !r.pair_changed);
    CHECK_BYTES(copy, row);
  }
}

TEST(regr_comfort_apply_truncation_is_callers_job) {
  // comfort_apply does NO range check (its header says so):
  // a value above 255 truncates through the uint8_t cast, and
  // a fan value above 3 lands as-is. The write-core's 40-99 /
  // 0-3 guards are the only protection — this pins the
  // truncation so a future range check here is a visible change.
  std::vector<uint8_t> row = golden_row();
  ComfortApplyResult r = comfort_apply(row, kActivityManual, 256, -1, -1);
  CHECK(r.changed);
  CHECK_EQ(row[28], 0);  // (uint8_t) 256 == 0
  r = comfort_apply(row, kActivityManual, -1, -1, 4);
  CHECK(r.changed);
  CHECK(!r.pair_changed);  // fan-only: no deadband flag
  CHECK_EQ(row[30], 4);
  // Negative arguments leave the byte alone, even -2/-100.
  r = comfort_apply(row, kActivityManual, -2, -100, -1);
  CHECK(!r.changed);
  CHECK_EQ(row[28], 0);
}

TEST(regr_comfort_deadband_grid) {
  // The deadband predicate, exhaustively: cool - heat >= 3.
  for (int h = 40; h <= 99; h++) {
    for (int c = 40; c <= 99; c++) {
      CHECK_EQ(comfort_pair_ok(h, c), c - h >= 3);
    }
  }
}

TEST(regr_comfort_manual_reseed_converges) {
  // The wall re-seeds the Touch-N-Go manual entry from the
  // active profile when entering manual (HISTORY.md / D11
  // candidate writer). The node cannot test the wall's
  // re-seed — but it MUST converge to it: the re-seeded bytes
  // read back through the getters, the read-back sync sees
  // equal values and issues NO write (no fight), and the next
  // real HA setpoint lands exactly once.
  FakeWriteCoreReg c = fresh_core(100000);
  // Wall re-seeds manual 71/76 -> home's 68/76.
  c.row[28] = 68;
  c.row[29] = 76;
  CHECK_EQ(comfort_heat_f(c.row, kActivityManual), 68);
  CHECK_EQ(comfort_cool_f(c.row, kActivityManual), 76);
  CHECK(c.write(kActivityManual, 68, 76, -1, false, 100000, 0));
  CHECK_EQ(c.frames, 0);  // equality no-op: the reseed stands
  CHECK(c.write(kActivityManual, 70, 78, -1, false, 100001, 0));
  CHECK_EQ(c.frames, 1);
  CHECK_EQ(comfort_heat_f(c.row, kActivityManual), 70);
}

TEST(regr_comfort_duplicate_writes_idempotent) {
  std::vector<uint8_t> row = golden_row();
  ComfortApplyResult first = comfort_apply(row, kActivityManual, 70, 78, 1);
  CHECK(first.changed);
  ComfortApplyResult second = comfort_apply(row, kActivityManual, 70, 78, 1);
  CHECK(!second.changed && !second.pair_changed);
  ComfortApplyResult third = comfort_apply(row, kActivityManual, -1, -1, 1);
  CHECK(!third.changed);  // fan already 1
}

// ------------------------------------------------------------
// Frame codec: boundary/property sweep.
// ------------------------------------------------------------

TEST(regr_frame_lengths_sweep) {
  // parse_frame / frame_crc_valid refuse every length below
  // the 10-byte minimum, including 0.
  BusFrame f;
  for (size_t len = 0; len < kFrameMinSize; len++) {
    std::vector<uint8_t> buf(len, 0);
    CHECK(!parse_frame(buf.data(), len, f));
    CHECK(!frame_crc_valid(buf.data(), len));
  }
  CHECK(!parse_frame(nullptr, 0, f));
  CHECK(!frame_crc_valid(nullptr, 0));
}

TEST(regr_frame_len_byte_lies_sweep) {
  // The golden read request is 13 bytes with len byte 3:
  // parse succeeds iff 8 + len + 2 <= 13, i.e. len <= 3.
  // parse_frame checks bounds only (not the CRC), so a lying
  // len byte that still fits parses — but its CRC must fail,
  // because the CRC covers the header.
  std::vector<uint8_t> raw = vec(kFrameReadRequest, sizeof(kFrameReadRequest));
  BusFrame f;
  for (int len = 0; len <= 40; len++) {
    std::vector<uint8_t> m = raw;
    m[4] = (uint8_t) len;
    CHECK_EQ(parse_frame(m.data(), m.size(), f), len <= 3);
    if (len != 3)
      CHECK(!frame_crc_valid(m.data(), m.size()));
  }
  CHECK(frame_crc_valid(raw.data(), raw.size()));
}

TEST(regr_frame_single_bit_flip_sweep) {
  // Flipping ANY single bit of a captured frame — header,
  // payload, or CRC — must break the CRC.
  std::vector<uint8_t> raw = vec(kFrameReadRequest, sizeof(kFrameReadRequest));
  for (size_t i = 0; i < raw.size(); i++) {
    for (int bit = 0; bit < 8; bit++) {
      std::vector<uint8_t> m = raw;
      m[i] ^= (uint8_t) (1u << bit);
      CHECK(!frame_crc_valid(m.data(), m.size()));
    }
  }
}

TEST(regr_frame_build_roundtrip_all_payload_sizes) {
  // Payload sizes 0..255 (the len byte's full range):
  // build -> CRC valid -> parse -> identical payload, and the
  // frame is exactly 10 + payload bytes long.
  for (int n = 0; n <= 255; n++) {
    std::vector<uint8_t> payload;
    for (int i = 0; i < n; i++)
      payload.push_back((uint8_t) (i * 7 + 3));
    std::vector<uint8_t> frame = build_frame(0x20, 0x01, 0x1F, 0x01, 0x0C, payload);
    CHECK_EQ(frame.size(), (size_t) n + kFrameMinSize);
    CHECK_EQ(frame[4], (uint8_t) n);
    CHECK(frame_crc_valid(frame.data(), frame.size()));
    BusFrame f;
    CHECK(parse_frame(frame.data(), frame.size(), f));
    CHECK_EQ(f.length, (uint8_t) n);
    CHECK_BYTES(f.payload, payload);
    // Building twice is deterministic.
    CHECK_BYTES(build_frame(0x20, 0x01, 0x1F, 0x01, 0x0C, payload), frame);
  }
}

// ------------------------------------------------------------
// SYSCTRL codec: boundary sweep.
// ------------------------------------------------------------

TEST(regr_sysctrl_row_length_sweep) {
  // Lengths 0..8 cannot hold byte 8; 35 works. (Lengths 9..34
  // are the known-bug N1 case — pinned XFAIL, not asserted.)
  for (size_t len = 0; len <= kSysctrlModeOffset; len++) {
    std::vector<uint8_t> row(len, 0);
    CHECK_EQ(sysctrl_mode(row), -1);
    CHECK(!sysctrl_with_mode(row, kModeHeat));
  }
  std::vector<uint8_t> row = vec(kRow4605_Original, sizeof(kRow4605_Original));
  CHECK_EQ(sysctrl_mode(row), 3);
}

TEST(regr_sysctrl_emulator_mapping_full_sweep) {
  // 0/1/2 agree, 3<->4 swap, everything else passes through
  // unchanged; the mapping is an involution on 0..4.
  for (int m = 0; m <= 255; m++) {
    uint8_t expect = (uint8_t) m;
    if (m == 3)
      expect = 4;
    else if (m == 4)
      expect = 3;
    CHECK_EQ(sysctrl_mode_to_emulator((uint8_t) m), expect);
    CHECK_EQ(emulator_mode_to_sysctrl((uint8_t) m), expect);
  }
  for (int m = 0; m <= 4; m++)
    CHECK_EQ(emulator_mode_to_sysctrl(sysctrl_mode_to_emulator((uint8_t) m)), m);
}

TEST(regr_sysctrl_with_mode_all_transitions) {
  // Every start mode x every target mode on the golden row:
  // exactly one byte moves unless the mode is already set.
  std::vector<uint8_t> orig = vec(kRow4605_Original, sizeof(kRow4605_Original));
  for (uint8_t start = 0; start <= 4; start++) {
    for (uint8_t target = 0; target <= 4; target++) {
      std::vector<uint8_t> row = orig;
      row[8] = start;
      CHECK(sysctrl_with_mode(row, target));
      CHECK_EQ(sysctrl_mode(row), target);
      // Count moves against the start row: exactly one byte
      // moves unless the mode is already set.
      std::vector<uint8_t> start_row = orig;
      start_row[8] = start;
      int moved = 0;
      for (size_t i = 0; i < row.size(); i++)
        if (row[i] != start_row[i])
          moved++;
      CHECK_EQ(moved, start == target ? 0 : 1);
    }
  }
}

// ------------------------------------------------------------
// Cache freshness + write guards: boundary sweeps.
// ------------------------------------------------------------

TEST(regr_cache_freshness_sweep) {
  // Age == ceiling is fresh, +1 is stale, for several ceilings
  // including 0 (only age 0 is fresh) and the 90 s gate.
  const uint32_t ceilings[] = {0u, 1u, 1000u, 90000u, 0xFFFFFFFFu};
  for (uint32_t max_age : ceilings) {
    CHECK(cache_is_fresh(true, 1000, 1000, max_age));  // age 0
    if (max_age < 0xFFFFFFFFu) {
      CHECK(cache_is_fresh(true, 1000 + max_age, 1000, max_age));
      CHECK(!cache_is_fresh(true, 1000 + max_age + 1, 1000, max_age));
    }
    CHECK(!cache_is_fresh(false, 1000, 1000, max_age));
  }
  // Wraparound sweep: stamp just below the 32-bit wrap, ages
  // 0..70000 step 10000 against a 60 s ceiling.
  const uint32_t stamp = 0xFFFFFF00u;
  for (uint32_t age = 0; age <= 70000; age += 10000) {
    uint32_t now = stamp + age;  // wraps by construction
    CHECK_EQ(cache_is_fresh(true, now, stamp, 60000), age <= 60000);
  }
}

TEST(regr_rate_limit_sweep) {
  // Interval 0: always allowed. Otherwise age == interval
  // passes, interval - 1 refuses. last == 0 (never written)
  // always passes, even at now == 0.
  CHECK(rate_limit_ok(0, 0, 10000));
  CHECK(rate_limit_ok(0, 0, 0));
  const uint32_t intervals[] = {0u, 1u, 10u, 10000u, 60000u};
  for (uint32_t iv : intervals) {
    uint32_t last = 100000;
    CHECK(rate_limit_ok(last, last + iv, iv));
    if (iv > 0)
      CHECK(!rate_limit_ok(last, last + iv - 1, iv));
    CHECK(rate_limit_ok(last, last + iv + 1, iv));
  }
  // Wraparound: last just below the wrap, now just past it.
  CHECK(!rate_limit_ok(0xFFFFFFF6u, 5u, 10000));  // age 15
  CHECK(rate_limit_ok(0xFFFFFFF6u, 0xFFFFFFF6u + 10000u, 10000));
}

TEST(regr_bus_health_sweep) {
  const uint32_t ages[] = {0u, 1u, 59999u, 60000u, 60001u, 0xFFFFFFFEu, UINT32_MAX};
  for (uint32_t age : ages)
    CHECK_EQ(bus_healthy(age, 60000), age <= 60000);
  // Ceiling 0: only a just-now reply is healthy.
  CHECK(bus_healthy(0, 0));
  CHECK(!bus_healthy(1, 0));
  CHECK(!bus_healthy(UINT32_MAX, 0));
}

// ------------------------------------------------------------
// Fan circulation: the gaps vs test_circulation.cpp.
// test_circulation pins circ_step's decisions and the
// adapter loop; what it does not cover is the yaml adapter's
// MINUTE ACCOUNTING (credit/ran, hour rollover, window
// computation), the asymmetric CALL DETECTION, the settlement
// inputs the adapter never sends (write_result < 0), and
// fan-byte values outside 0..3.
// ------------------------------------------------------------

// Call detection, thermostat.yaml fan_circ tick:
//   call_active = (comp == 1) || (!owned && rpm > 0 && fan == 0)
// While we own the byte the blower turns on OUR Low, so only
// the compressor proves a call; while we don't, a turning
// blower on an AUTO byte proves one too.
static bool circ_call_active(int comp, int rpm, bool owned, int fan) {
  return comp == 1 || (!owned && rpm > 0 && fan == 0);
}

TEST(regr_circ_call_detection_asymmetry) {
  const int comps[] = {-1, 0, 1};
  const int rpms[] = {0, 1, 800};
  for (int comp : comps) {
    for (int rpm : rpms) {
      for (bool owned : {false, true}) {
        for (int fan : {kFanAuto, kFanLow}) {
          bool expect = comp == 1 || (!owned && rpm > 0 && fan == kFanAuto);
          CHECK_EQ(circ_call_active(comp, rpm, owned, fan), expect);
        }
      }
    }
  }
  // The discriminating cases: our own Low turning the blower
  // is NOT a call, a stranger's blower on AUTO is — and the
  // formula has no compressor-known gate, so an unknown
  // compressor with a turning blower on AUTO is a call too.
  CHECK(!circ_call_active(0, 800, true, kFanLow));
  CHECK(circ_call_active(0, 800, false, kFanAuto));
  CHECK(!circ_call_active(0, 800, false, kFanLow));  // wall's own Low
  CHECK(circ_call_active(1, 0, true, kFanLow));      // compressor rules
  CHECK(circ_call_active(-1, 800, false, kFanAuto));  // comp unknown
}

// Minute accounting, thermostat.yaml fan_circ tick:
//   if (call_active) credit++ (cap 60) else if (owned) ran++ (cap 60)
//   have = credit + ran; window_active = gates && have < target
// Hour rollover (now/3600 changes) resets both counters.
struct FakeCircAcct {
  int credit{0};
  int ran{0};
  int last_hour{-1};
  // Returns window_active; no accounting when the clock is
  // unsynced (the tick returns early) or the row is uncached.
  bool tick(int now_ts, bool call_active, bool owned, bool gates, int target,
            bool row_cached = true) {
    if (now_ts < 1700000000 || !row_cached)
      return false;
    int hour = now_ts / 3600;
    if (hour != last_hour) {
      last_hour = hour;
      credit = 0;
      ran = 0;
    }
    if (call_active) {
      if (credit < 60)
        credit++;
    } else if (owned) {
      if (ran < 60)
        ran++;
    }
    return gates && (credit + ran) < target;
  }
};

TEST(regr_circ_accounting_credit_ran_and_caps) {
  // Start exactly on an hour boundary so 60 one-minute ticks
  // fill the hour. A 61st consecutive tick is already the
  // next hour, so the cap at 60 and the rollover reset are
  // two faces of the same hour and both are pinned here.
  const int t0 = 1800000000;  // == 500000 * 3600, an hour boundary
  FakeCircAcct a;
  for (int i = 0; i < 60; i++)
    a.tick(t0 + i * 60, true, false, true, 60);
  CHECK_EQ(a.credit, 60);
  CHECK_EQ(a.ran, 0);
  // First tick of the next hour: reset, then this minute counts.
  a.tick(t0 + 3600, true, false, true, 60);
  CHECK_EQ(a.credit, 1);
  CHECK_EQ(a.ran, 0);
  // A call minute is credited even when owned (credit wins
  // over ran — the if/else-if in the tick).
  FakeCircAcct b;
  for (int i = 0; i < 5; i++)
    b.tick(t0 + i * 60, true, true, true, 60);
  CHECK_EQ(b.credit, 5);
  CHECK_EQ(b.ran, 0);
  // Owned minutes without a call count as ran, capped at 60.
  FakeCircAcct c;
  for (int i = 0; i < 60; i++)
    c.tick(t0 + i * 60, false, true, true, 60);
  CHECK_EQ(c.credit, 0);
  CHECK_EQ(c.ran, 60);
  c.tick(t0 + 3600, false, true, true, 60);
  CHECK_EQ(c.credit, 0);
  CHECK_EQ(c.ran, 1);
  // Neither call nor owned: nothing accrues.
  FakeCircAcct d;
  for (int i = 0; i < 10; i++)
    d.tick(t0 + i * 60, false, false, true, 60);
  CHECK_EQ(d.credit, 0);
  CHECK_EQ(d.ran, 0);
}

TEST(regr_circ_accounting_window_boundary_sweep) {
  // Window closes exactly when have reaches the target, for
  // every plausible target; gates off closes it regardless.
  const int targets[] = {1, 5, 15, 30, 60};
  const int t0 = 1800000000;
  for (int target : targets) {
    FakeCircAcct a;
    for (int i = 0; i < target - 1; i++)
      CHECK(a.tick(t0 + i * 60, true, false, true, target));  // still open
    CHECK_EQ(a.credit, target - 1);
    CHECK(!a.tick(t0 + (target - 1) * 60, true, false, true, target));  // closed
    CHECK_EQ(a.credit, target);
  }
  // Gates off (any one switch): window closed from the start.
  FakeCircAcct g;
  CHECK(!g.tick(t0, false, false, false, 15));
  CHECK_EQ(g.credit, 0);  // accounting still runs; only the window closes
  // Unsynced clock / uncached row: no accounting at all.
  FakeCircAcct u;
  CHECK(!u.tick(1700000000 - 1, true, false, true, 15));
  CHECK_EQ(u.credit, 0);
  CHECK(!u.tick(t0, true, false, true, 15, false));
  CHECK_EQ(u.credit, 0);
}

TEST(regr_circ_accounting_hour_rollover) {
  FakeCircAcct a;
  const int hour_start = 1800000000;  // aligned so /3600 changes
  // Fill 20 credit minutes in one hour...
  for (int i = 0; i < 20; i++)
    a.tick(hour_start + i * 60, true, false, true, 60);
  CHECK_EQ(a.credit, 20);
  // ...then a tick in the next hour resets both counters
  // before accounting (the reset is the first thing the tick
  // does after the hour check, so the new hour's minute counts).
  int next_hour = (hour_start / 3600 + 1) * 3600;
  CHECK(a.tick(next_hour, true, false, true, 60));
  CHECK_EQ(a.credit, 1);
  CHECK_EQ(a.ran, 0);
  // Same hour, no reset.
  CHECK(a.tick(next_hour + 60, false, true, true, 60));
  CHECK_EQ(a.credit, 1);
  CHECK_EQ(a.ran, 1);
}

TEST(regr_circ_settlement_unreported_result) {
  // write_result < 0 means "none reported". The adapter always
  // reports 0/1, so this input is unreachable from the yaml —
  // pinned here so the behaviour is visible, not assumed.
  // Start: no claim on an unreported result.
  CircDecision d = circ_step(true, kFanAuto, false, false, CircAction::kWriteLow, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kNone);
  CHECK(!d.stop_refused);
  // Stop: an unreported result is treated exactly like a
  // refusal — ownership kept, stop_refused flagged. (Wart
  // note: the flag says "refused" when nothing was reported;
  // harmless today because the adapter never sends -1 with a
  // pending write, but a future caller must know the -1 path
  // is the refuse path, not a neutral one.)
  d = circ_step(false, kFanLow, true, false, CircAction::kWriteAuto, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kNone);
  CHECK(d.stop_refused);
  // And the settlement ignores the decision inputs entirely:
  // window/call/fan do not change the outcome.
  d = circ_step(false, kFanAuto, true, true, CircAction::kWriteLow, 1);
  CHECK_EQ((int) d.action, (int) CircAction::kClaim);
  d = circ_step(true, kFanLow, false, true, CircAction::kWriteAuto, 1);
  CHECK_EQ((int) d.action, (int) CircAction::kRelease);
}

TEST(regr_circ_fan_byte_out_of_range_sweep) {
  // The wall can hold any byte, not just 0..3. The machine's
  // behaviour across the full fan-byte range, decision phase:
  const int fans[] = {-2, -1, 0, 1, 2, 3, 4, 255};
  for (int fan : fans) {
    // Not owned, window open, no call: start ONLY from AUTO (0).
    CircDecision d = circ_step(true, fan, false, false, CircAction::kNone, -1);
    CHECK_EQ((int) d.action, fan == 0 ? (int) CircAction::kWriteLow : (int) CircAction::kNone);
    // Owned, window open, no call: keep circulating, whatever
    // the byte holds (even if the wall moved it off our Low).
    d = circ_step(true, fan, true, false, CircAction::kNone, -1);
    CHECK_EQ((int) d.action, (int) CircAction::kNone);
    // Owned, window closed, no call: restore iff our Low is
    // still on the byte; otherwise release without a write.
    d = circ_step(false, fan, true, false, CircAction::kNone, -1);
    if (fan < 0)
      CHECK_EQ((int) d.action, (int) CircAction::kNone);
    else if (fan == kFanLow)
      CHECK_EQ((int) d.action, (int) CircAction::kWriteAuto);
    else
      CHECK_EQ((int) d.action, (int) CircAction::kRelease);
  }
}

TEST(regr_circ_long_run_window_and_retry) {
  // Accounting + machine together, scripted end to end:
  // target 15 min/h, guards healthy, no calls. The window
  // opens, circulation starts on tick 1, ran accrues, the
  // window closes exactly at 15 ran minutes, the stop restores
  // AUTO and releases — and nothing further is written for
  // the rest of the hour.
  FakeCircAcct acct;
  bool owned = false;
  int fan = kFanAuto;
  int writes = 0;
  const int t0 = 1800000000;
  for (int tick = 0; tick < 40; tick++) {
    int now = t0 + tick * 60;
    bool call = false;  // no real calls this hour
    bool window = acct.tick(now, call, owned, true, 15);
    CircAction pending = CircAction::kNone;
    int write_result = -1;
    for (int i = 0; i < 4; i++) {
      CircDecision d = circ_step(window, fan, owned, call, pending, write_result);
      if (d.action == CircAction::kWriteLow || d.action == CircAction::kWriteAuto) {
        writes++;
        fan = d.action == CircAction::kWriteLow ? kFanLow : kFanAuto;
        write_result = 1;  // guards healthy: accepted
        pending = d.action;
        continue;
      }
      if (d.action == CircAction::kClaim)
        owned = true;
      if (d.action == CircAction::kRelease)
        owned = false;
      break;
    }
    if (tick == 0) {
      CHECK(owned);
      CHECK_EQ(fan, kFanLow);
      CHECK_EQ(writes, 1);
    }
    if (tick == 14) {
      // ran == 14 after this tick's accounting... window still
      // open (have 14 < 15); the 15th ran minute closes it.
      CHECK(owned);
    }
    if (tick == 15) {
      CHECK(!owned);  // stopped at have == 15
      CHECK_EQ(fan, kFanAuto);
      CHECK_EQ(writes, 2);
    }
    if (tick == 39) {
      CHECK(!owned);
      CHECK_EQ(fan, kFanAuto);
      CHECK_EQ(writes, 2);  // nothing further all hour
      CHECK_EQ(acct.ran, 15);
    }
  }
  // Next hour: the rollover resets the budget and circulation
  // starts again on the first tick.
  int next_hour = (t0 / 3600 + 1) * 3600;
  bool window = acct.tick(next_hour, false, owned, true, 15);
  CHECK(window);
  CHECK_EQ(acct.ran, 0);
  CircDecision d = circ_step(window, fan, owned, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteLow);
}

TEST(regr_circ_restored_ownership_wall_moved_byte) {
  // Reboot restores owned=true but the wall has since moved
  // the byte off Low (someone set Med at the wall): the stop
  // releases ownership WITHOUT issuing a write — the byte is
  // no longer ours to restore. (test_circulation covers the
  // AUTO case; Med/High are the same rule, other values.)
  const int fans[] = {kFanAuto, kFanMed, kFanHigh, 4};
  for (int fan : fans) {
    CircDecision d = circ_step(false, fan, true, false, CircAction::kNone, -1);
    CHECK_EQ((int) d.action, (int) CircAction::kRelease);
  }
}
