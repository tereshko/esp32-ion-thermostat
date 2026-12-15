// Write-core guards + timing (write_comfort_bytes_ /
// write_sysctrl_mode_ in firmware/components/infinitesp/
// infinitesp.cpp, and the install-discovery holdoff in loop()).
//
// The FakeWriteCore below composes the pure core's decisions
// exactly the way the component does — same guard order, same
// ceilings — the way test_cache.cpp's FakeCache composes the
// store/freshness pair and test_circulation.cpp's FakeAdapter
// composes the circulation machine. Guard order (header,
// infinitesp.h): SAM on -> ranges -> row cached -> row cache
// fresh (<= 90 s) -> base-row validation (R4: setpoints 40-99,
// fan 0-3, no embedded valid frame inside the row) -> equality
// no-op -> deadband on the resulting pair -> bus-health gate
// (reply within 60 s) -> global rate limit (10 s) -> queue ONE
// full-row func-0x0C RMW frame + write-through cache (data only,
// never the stamp) + rate-limit stamp. The sysctrl core mirrors
// it minus the setpoint-only guards (no range, no deadband) and
// with its own rate-limit stamp; its base-row validation checks
// the mode byte 0-4 and the same glued-frame scan. The
// discovery holdoff (180 s after the last 0x1F frame) is NOT a
// write guard: a write accepted during holdoff is queued and its
// frame is only transmitted once the holdoff expires (loop()
// drain is holdoff-gated).
//
// Short-row behavior (P0 N1 fixed, owner-approved): only the
// exact 35-byte layout is written — a 9..34-byte cached 4605 row
// used to go out short, and the wall then zero-filled the
// uncovered fields (docs/FIRMWARE-REVIEW-2026-12-10.md,
// docs/WRITE-4605-SEMANTICS.md §1). The fake below mirrors the
// component's current guards, including the R4 base-row
// validation step.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static constexpr uint32_t kCacheMaxAgeMs = 90000;    // MANUAL_WRITE_MAX_CACHE_AGE_MS
static constexpr uint32_t kRateMinMs = 10000;        // COMFORT/SYSCTRL_WRITE_MIN_INTERVAL_MS
static constexpr uint32_t kBusHealthMaxMs = 60000;   // BUS_HEALTH_MAX_REPLY_AGE_MS
static constexpr uint32_t kHoldoffMs = 180000;       // DISCOVERY_HOLDOFF_MS

static std::vector<uint8_t> row400a() {
  return std::vector<uint8_t>(kRow400A_20261030, kRow400A_20261030 + sizeof(kRow400A_20261030));
}
static std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

// Mirrors InfinitESPComponent::commissioning_holdoff_active_():
// discovery_seen_ && (millis() - last_discovery_ms_ <
// DISCOVERY_HOLDOFF_MS). Unsigned subtraction keeps the age
// correct across the millis() wrap.
static bool holdoff_active(bool discovery_seen, uint32_t now_ms, uint32_t last_discovery_ms) {
  return discovery_seen && (uint32_t) (now_ms - last_discovery_ms) < kHoldoffMs;
}

enum class WriteReason : int {
  kOk = 0,         // frame queued
  kNoop,           // success, no frame (already holds the bytes / nothing requested)
  kNoRow,          // row not in cache yet
  kStaleCache,     // row cache older than 90 s
  kDeadband,       // resulting pair would break cool >= heat + 3
  kBusUnhealthy,   // no thermostat reply within 60 s
  kRateLimit,      // a write was queued less than 10 s ago
  kRange,          // activity / value / mode out of range
  kBadRow,         // R4: cached base row failed validation (glued
                   // frame, setpoint/fan/mode out of range)
};

struct WriteOutcome {
  bool ok;
  WriteReason reason;
  bool queued;  // a frame went into the queue
};

struct FakeWriteCore {
  // Row cache: data + freshness stamp, composed exactly like
  // store_register_/register_fresh_ (test_cache.cpp's FakeCache).
  std::vector<uint8_t> comfort_row;
  bool comfort_has_stamp{false};
  uint32_t comfort_stamp{0};
  std::vector<uint8_t> sysctrl_row;
  bool sysctrl_has_stamp{false};
  uint32_t sysctrl_stamp{0};
  // Bus health: stamped ONLY on a real thermostat reply
  // (last_tstat_reply_ms_; 0 = never -> UINT32_MAX age).
  uint32_t last_tstat_reply_ms{0};
  // Separate rate-limit stamps: comfort and sysctrl writes do
  // not share a budget (last_comfort_write_ms_ /
  // last_sysctrl_write_ms_).
  uint32_t last_comfort_write_ms{0};
  uint32_t last_sysctrl_write_ms{0};
  // Queued frames (send_write_frame_): payloads waiting for the
  // loop() drain; drained frames are counted, not kept.
  std::vector<std::vector<uint8_t>> queued;
  int frames_sent{0};

  // A real reply stores the row AND stamps it, and proves bus
  // health at the same time.
  void receive_comfort_reply(const std::vector<uint8_t> &row, uint32_t now_ms) {
    comfort_row = row;
    if (cache_stamp_on_store(true)) {
      comfort_stamp = now_ms;
      comfort_has_stamp = true;
    }
    last_tstat_reply_ms = now_ms;
  }
  void receive_sysctrl_reply(const std::vector<uint8_t> &row, uint32_t now_ms) {
    sysctrl_row = row;
    if (cache_stamp_on_store(true)) {
      sysctrl_stamp = now_ms;
      sysctrl_has_stamp = true;
    }
    last_tstat_reply_ms = now_ms;
  }
  // A reply for any other register proves bus health without
  // touching either row's freshness stamp.
  void reply_seen(uint32_t now_ms) { last_tstat_reply_ms = now_ms; }

  uint32_t reply_age(uint32_t now_ms) const {
    if (last_tstat_reply_ms == 0)
      return UINT32_MAX;
    return (uint32_t) (now_ms - last_tstat_reply_ms);
  }
  bool bus_ok(uint32_t now_ms) const { return bus_healthy(reply_age(now_ms), kBusHealthMaxMs); }

  WriteOutcome write_comfort(uint8_t activity, int heat_f, int cool_f, int fan_mode,
                             uint32_t now_ms, bool deadband_exempt = false) {
    if (activity >= kComfortActivityCount)
      return {false, WriteReason::kRange, false};
    if ((heat_f >= 0 && (heat_f < 40 || heat_f > 99)) ||
        (cool_f >= 0 && (cool_f < 40 || cool_f > 99)) || (fan_mode >= 0 && fan_mode > kFanHigh))
      return {false, WriteReason::kRange, false};
    if (heat_f < 0 && cool_f < 0 && fan_mode < 0)
      return {true, WriteReason::kNoop, false};  // nothing requested — vacuous no-op
    if (comfort_row.size() < kComfortRowSize)
      return {false, WriteReason::kNoRow, false};
    if (!cache_is_fresh(comfort_has_stamp, now_ms, comfort_stamp, kCacheMaxAgeMs))
      return {false, WriteReason::kStaleCache, false};
    // R4: the cached row IS the write — refuse a glued or
    // out-of-range base row, do not repair it.
    if (comfort_row_valid_for_rmw(comfort_row) != RowValidation::kOk)
      return {false, WriteReason::kBadRow, false};
    std::vector<uint8_t> new_row = comfort_row;
    ComfortApplyResult applied = comfort_apply(new_row, activity, heat_f, cool_f, fan_mode);
    if (!applied.changed)
      return {true, WriteReason::kNoop, false};
    size_t base = (size_t) activity * kComfortEntrySize;
    if (applied.pair_changed && !deadband_exempt &&
        !comfort_pair_ok(new_row[base + 0], new_row[base + 1]))
      return {false, WriteReason::kDeadband, false};
    if (!bus_ok(now_ms))
      return {false, WriteReason::kBusUnhealthy, false};
    if (!rate_limit_ok(last_comfort_write_ms, now_ms, kRateMinMs))
      return {false, WriteReason::kRateLimit, false};
    std::vector<uint8_t> payload = {0x00, 0x40, 0x0A};
    payload.insert(payload.end(), new_row.begin(), new_row.end());
    queued.push_back(payload);
    // Write-through: refresh the data, never the stamp.
    comfort_row = new_row;
    last_comfort_write_ms = now_ms;
    return {true, WriteReason::kOk, true};
  }

  WriteOutcome write_sysctrl(uint8_t mode, uint32_t now_ms) {
    if (mode > kModeFanOnly)
      return {false, WriteReason::kRange, false};
    // N1 fixed: only the exact 35-byte layout is written; a short or
    // long cached row is refused (the wall zero-fills short writes).
    if (sysctrl_row.size() != kSysctrlRowSize)
      return {false, WriteReason::kNoRow, false};
    if (!cache_is_fresh(sysctrl_has_stamp, now_ms, sysctrl_stamp, kCacheMaxAgeMs))
      return {false, WriteReason::kStaleCache, false};
    // R4: the cached row IS the write — refuse a glued base row
    // or a mode byte outside 0-4, do not repair it.
    if (sysctrl_row_valid_for_rmw(sysctrl_row) != RowValidation::kOk)
      return {false, WriteReason::kBadRow, false};
    if (sysctrl_mode(sysctrl_row) == (int) mode)
      return {true, WriteReason::kNoop, false};
    if (!bus_ok(now_ms))
      return {false, WriteReason::kBusUnhealthy, false};
    if (!rate_limit_ok(last_sysctrl_write_ms, now_ms, kRateMinMs))
      return {false, WriteReason::kRateLimit, false};
    std::vector<uint8_t> new_row = sysctrl_row;
    sysctrl_with_mode(new_row, mode);
    std::vector<uint8_t> payload = {0x00, 0x46, 0x05};
    payload.insert(payload.end(), new_row.begin(), new_row.end());
    queued.push_back(payload);
    sysctrl_row = new_row;  // write-through: data only, no stamp
    last_sysctrl_write_ms = now_ms;
    return {true, WriteReason::kOk, true};
  }

  // loop() drain: due frames transmit only while the holdoff is
  // inactive; during holdoff they stay queued.
  int drain(uint32_t now_ms, bool discovery_seen, uint32_t last_discovery_ms) {
    if (holdoff_active(discovery_seen, now_ms, last_discovery_ms))
      return 0;
    int n = (int) queued.size();
    frames_sent += n;
    queued.clear();
    return n;
  }
};

static int reason(WriteReason r) { return (int) r; }

// ---- Rate limit: 10 s ---------------------------------------

TEST(write_rate_limit_boundaries_9900_10000_10100) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // Manual slot holds 71/76; each write moves heat by one.
  WriteOutcome w1 = c.write_comfort(kActivityManual, 72, -1, -1, 10000);
  CHECK(w1.ok);
  CHECK(w1.queued);
  // 9.9 s after the previous write: refused.
  WriteOutcome early = c.write_comfort(kActivityManual, 73, -1, -1, 19900);
  CHECK(!early.ok);
  CHECK_EQ(reason(early.reason), reason(WriteReason::kRateLimit));
  CHECK(!early.queued);
  // Exactly 10.0 s: allowed.
  WriteOutcome at = c.write_comfort(kActivityManual, 73, -1, -1, 20000);
  CHECK(at.ok);
  CHECK(at.queued);
  // 9.9 s after that one: refused again. (Cool moves to 79 so
  // the pair stays inside the deadband; the rate limit is the
  // only guard that may refuse here.)
  WriteOutcome early2 = c.write_comfort(kActivityManual, -1, 79, -1, 29900);
  CHECK(!early2.ok);
  CHECK_EQ(reason(early2.reason), reason(WriteReason::kRateLimit));
  // Exactly 10.0 s: allowed; 10.1 s after the next is allowed too.
  WriteOutcome at2 = c.write_comfort(kActivityManual, -1, 79, -1, 30000);
  CHECK(at2.ok);
  WriteOutcome late = c.write_comfort(kActivityManual, 73, 80, -1, 40100);
  CHECK(late.ok);
  CHECK(late.queued);
  CHECK_EQ(c.queued.size(), 4u);
}

TEST(write_rate_limit_first_write_of_boot_always_allowed) {
  // A zero last-write stamp means no write yet this boot.
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 5);
  WriteOutcome w = c.write_comfort(kActivityManual, 72, -1, -1, 5);
  CHECK(w.ok);
  CHECK(w.queued);
}

TEST(write_rate_limit_wraparound) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 0xFFFFF000u);
  c.reply_seen(0xFFFFF000u);
  WriteOutcome w1 = c.write_comfort(kActivityManual, 72, -1, -1, 0xFFFFFF00u);
  CHECK(w1.ok);
  // 9900 ms later, across the wrap: refused.
  WriteOutcome early = c.write_comfort(kActivityManual, 73, -1, -1, 0x000025ACu);
  CHECK(!early.ok);
  CHECK_EQ(reason(early.reason), reason(WriteReason::kRateLimit));
  // Exactly 10000 ms after, across the wrap: allowed.
  WriteOutcome at = c.write_comfort(kActivityManual, 73, -1, -1, 0x00002610u);
  CHECK(at.ok);
  CHECK(at.queued);
  // 10100 ms after the second: allowed. The bus reply is
  // refreshed by another register so the 60 s bus gate does not
  // mask the rate decision this far past the row reply.
  c.reply_seen(0x00002610u);
  WriteOutcome late = c.write_comfort(kActivityManual, -1, 79, -1, 0x00004D84u);
  CHECK(late.ok);
}

TEST(write_rate_limit_independent_stamps_comfort_vs_sysctrl) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  c.receive_sysctrl_reply(row4605(), 1000);
  // A comfort write at t=10000 consumes only the comfort budget.
  WriteOutcome cw = c.write_comfort(kActivityManual, 72, -1, -1, 10000);
  CHECK(cw.ok);
  // A mode write 100 ms later is allowed: its own stamp is 0.
  WriteOutcome sw = c.write_sysctrl(kModeHeat, 10100);
  CHECK(sw.ok);
  CHECK(sw.queued);
  // The mode write consumed only the sysctrl budget: a second
  // mode write 9.9 s later is refused...
  WriteOutcome sw_early = c.write_sysctrl(kModeCool, 20000);
  CHECK(!sw_early.ok);
  CHECK_EQ(reason(sw_early.reason), reason(WriteReason::kRateLimit));
  // ...while a comfort write 10 s after the FIRST comfort write
  // is allowed even though a mode write landed in between.
  WriteOutcome cw2 = c.write_comfort(kActivityManual, 73, -1, -1, 20000);
  CHECK(cw2.ok);
  // And the sysctrl budget opens at its own 10 s mark.
  WriteOutcome sw2 = c.write_sysctrl(kModeCool, 20100);
  CHECK(sw2.ok);
}

TEST(write_refusal_consumes_no_rate_budget) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  WriteOutcome w1 = c.write_comfort(kActivityManual, 72, -1, -1, 10000);
  CHECK(w1.ok);
  // Refused at t=15000 (rate limit): the refusal must not move
  // the stamp, or the next write would be pushed to t=25000.
  WriteOutcome refused = c.write_comfort(kActivityManual, 73, -1, -1, 15000);
  CHECK(!refused.ok);
  WriteOutcome w2 = c.write_comfort(kActivityManual, 73, -1, -1, 20000);
  CHECK(w2.ok);  // 10 s after the ACCEPTED write, not the refusal
}

// ---- Row-cache age: 90 s ------------------------------------

TEST(write_cache_age_boundaries_89_90_91_seconds) {
  // One fresh core per age: a successful write would stamp the
  // rate limiter and mask the cache decision on the next try.
  // reply_seen() at the write time keeps the 60 s bus gate out
  // of the way — it proves bus health without touching the row
  // stamp, which is exactly the independence under test.
  FakeWriteCore c89;
  c89.receive_comfort_reply(row400a(), 1000);
  c89.reply_seen(1000 + 89000);
  CHECK(c89.write_comfort(kActivityManual, 72, -1, -1, 1000 + 89000).ok);  // age 89 s
  FakeWriteCore c90;
  c90.receive_comfort_reply(row400a(), 1000);
  c90.reply_seen(1000 + 90000);
  CHECK(c90.write_comfort(kActivityManual, 72, -1, -1, 1000 + 90000).ok);  // age == 90 s: fresh
  FakeWriteCore c91;
  c91.receive_comfort_reply(row400a(), 1000);
  c91.reply_seen(1000 + 91000);
  WriteOutcome stale = c91.write_comfort(kActivityManual, 72, -1, -1, 1000 + 91000);
  CHECK(!stale.ok);
  CHECK_EQ(reason(stale.reason), reason(WriteReason::kStaleCache));
  CHECK(!stale.queued);
}

TEST(write_cache_age_boundaries_sysctrl_89_90_91_seconds) {
  FakeWriteCore c89;
  c89.receive_sysctrl_reply(row4605(), 1000);
  c89.reply_seen(1000 + 89000);
  CHECK(c89.write_sysctrl(kModeHeat, 1000 + 89000).ok);
  FakeWriteCore c90;
  c90.receive_sysctrl_reply(row4605(), 1000);
  c90.reply_seen(1000 + 90000);
  CHECK(c90.write_sysctrl(kModeHeat, 1000 + 90000).ok);
  FakeWriteCore c91;
  c91.receive_sysctrl_reply(row4605(), 1000);
  c91.reply_seen(1000 + 91000);
  WriteOutcome stale = c91.write_sysctrl(kModeHeat, 1000 + 91000);
  CHECK(!stale.ok);
  CHECK_EQ(reason(stale.reason), reason(WriteReason::kStaleCache));
}

TEST(write_never_refreshes_row_timestamp) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // Our own write at t=50000 updates the data...
  WriteOutcome w = c.write_comfort(kActivityManual, 72, -1, -1, 50000);
  CHECK(w.ok);
  CHECK_EQ(comfort_heat_f(c.comfort_row, kActivityManual), 72);
  CHECK_EQ(c.comfort_stamp, 1000u);  // ...but not the stamp
  // ...so the row still goes stale on the reply's schedule: at
  // t=91001 the age from the reply is 90001 s-ms and the write
  // is refused, even though a write landed 41 s earlier.
  WriteOutcome stale = c.write_comfort(kActivityManual, 73, -1, -1, 91001);
  CHECK(!stale.ok);
  CHECK_EQ(reason(stale.reason), reason(WriteReason::kStaleCache));
  // A later real reply re-stamps and writes work again.
  c.receive_comfort_reply(c.comfort_row, 200000);
  CHECK(c.write_comfort(kActivityManual, 73, -1, -1, 200000).ok);
}

TEST(write_cache_age_wraparound) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 0xFFFFFFF0u);
  // Age 32 across the wrap: fresh.
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 0x00000010u).ok);
  FakeWriteCore c2;
  c2.receive_comfort_reply(row400a(), 0xFFFFFFF0u);
  c2.reply_seen(0x00015F80u);  // bus proved fresh; cache age is the question
  // Age exactly 90000 across the wrap: fresh (boundary).
  CHECK(c2.write_comfort(kActivityManual, 72, -1, -1, 0x00015F80u).ok);
  FakeWriteCore c3;
  c3.receive_comfort_reply(row400a(), 0xFFFFFFF0u);
  c3.reply_seen(0x00015F81u);
  // Age 90001 across the wrap: stale.
  WriteOutcome stale = c3.write_comfort(kActivityManual, 72, -1, -1, 0x00015F81u);
  CHECK(!stale.ok);
  CHECK_EQ(reason(stale.reason), reason(WriteReason::kStaleCache));
}

TEST(write_row_never_cached_refused_distinct_from_stale) {
  FakeWriteCore c;  // no reply ever: no row, no stamp
  WriteOutcome w = c.write_comfort(kActivityManual, 72, -1, -1, 1000);
  CHECK(!w.ok);
  CHECK_EQ(reason(w.reason), reason(WriteReason::kNoRow));
  WriteOutcome s = c.write_sysctrl(kModeHeat, 1000);
  CHECK(!s.ok);
  CHECK_EQ(reason(s.reason), reason(WriteReason::kNoRow));
}

// ---- Holdoff: 180 s after 0x1F ------------------------------

TEST(holdoff_boundaries_179_180_181_seconds) {
  const uint32_t last = 1000;
  CHECK(holdoff_active(true, last + 179999, last));   // 179.999 s: active
  CHECK(!holdoff_active(true, last + 180000, last));  // exactly 180 s: expired
  CHECK(!holdoff_active(true, last + 180001, last));  // 181 s: expired
  CHECK(holdoff_active(true, last, last));            // the 0x1F frame itself
  CHECK(holdoff_active(true, last + 1, last));
}

TEST(holdoff_never_seen_is_inactive) {
  CHECK(!holdoff_active(false, 0, 0));
  CHECK(!holdoff_active(false, 1000000, 0));
  CHECK(!holdoff_active(false, 1000000, 999000));
}

TEST(holdoff_wraparound) {
  const uint32_t last = 0xFFFFFF00u;
  CHECK(holdoff_active(true, 0x00000100u, last));   // age 512 across the wrap
  CHECK(holdoff_active(true, 0x0002BE1Fu, last));   // age 179999 across the wrap
  CHECK(!holdoff_active(true, 0x0002BF20u, last));  // age exactly 180000: expired
  CHECK(!holdoff_active(true, 0x0002BF21u, last));  // age 180001: expired
}

TEST(holdoff_holds_queued_writes_until_expiry) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // A write DURING the holdoff passes the guards and queues —
  // the holdoff is a drain gate, not a write guard.
  WriteOutcome w = c.write_comfort(kActivityManual, 72, -1, -1, 50000);
  CHECK(w.ok);
  CHECK(w.queued);
  CHECK_EQ(c.queued.size(), 1u);
  // 100 s after the 0x1F frame: still held.
  CHECK_EQ(c.drain(100000, true, 1000), 0);
  CHECK_EQ(c.queued.size(), 1u);
  CHECK_EQ(c.frames_sent, 0);
  // 179 s after: still held.
  CHECK_EQ(c.drain(1000 + 179000, true, 1000), 0);
  // 181 s after: the drain transmits.
  CHECK_EQ(c.drain(1000 + 181000, true, 1000), 1);
  CHECK_EQ(c.queued.size(), 0u);
  CHECK_EQ(c.frames_sent, 1);
}

TEST(holdoff_rearms_on_a_new_0x1f_frame) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 50000).ok);
  // A second 0x1F burst at t=100000 re-arms the window: the
  // frame queued at t=50000 must NOT go out at t=181000.
  CHECK_EQ(c.drain(1000 + 181000, true, 100000), 0);
  CHECK_EQ(c.queued.size(), 1u);
  // It goes out 180 s after the SECOND burst.
  CHECK_EQ(c.drain(100000 + 180000, true, 100000), 1);
  CHECK_EQ(c.frames_sent, 1);
}

// ---- Bus-health gate: 60 s ----------------------------------

TEST(write_bus_health_boundaries_59_60_61_seconds) {
  FakeWriteCore c59;
  c59.receive_comfort_reply(row400a(), 1000);
  CHECK(c59.write_comfort(kActivityManual, 72, -1, -1, 1000 + 59999).ok);  // age 59.999 s
  FakeWriteCore c60;
  c60.receive_comfort_reply(row400a(), 1000);
  CHECK(c60.write_comfort(kActivityManual, 72, -1, -1, 1000 + 60000).ok);  // age == 60 s: healthy
  FakeWriteCore c61;
  c61.receive_comfort_reply(row400a(), 1000);
  WriteOutcome bad = c61.write_comfort(kActivityManual, 72, -1, -1, 1000 + 60001);
  CHECK(!bad.ok);
  CHECK_EQ(reason(bad.reason), reason(WriteReason::kBusUnhealthy));
  CHECK(!bad.queued);
}

TEST(write_bus_health_never_answered_refused) {
  // The row is cached and fresh, but the thermostat has never
  // answered a poll: the bus-health gate refuses on its own.
  FakeWriteCore c;
  c.comfort_row = row400a();
  c.comfort_has_stamp = true;
  c.comfort_stamp = 1000;
  // last_tstat_reply_ms stays 0 -> reply age UINT32_MAX.
  CHECK_EQ(c.reply_age(5000), 0xFFFFFFFFu);
  WriteOutcome bad = c.write_comfort(kActivityManual, 72, -1, -1, 5000);
  CHECK(!bad.ok);
  CHECK_EQ(reason(bad.reason), reason(WriteReason::kBusUnhealthy));
}

TEST(write_bus_health_wraparound) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 0xFFFFFF00u);
  // Reply age exactly 60000 across the wrap: healthy.
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 0x0000E960u).ok);
  FakeWriteCore c2;
  c2.receive_comfort_reply(row400a(), 0xFFFFFF00u);
  // Reply age 60001 across the wrap: unhealthy.
  WriteOutcome bad = c2.write_comfort(kActivityManual, 72, -1, -1, 0x0000E961u);
  CHECK(!bad.ok);
  CHECK_EQ(reason(bad.reason), reason(WriteReason::kBusUnhealthy));
}

TEST(write_bus_health_proved_by_other_registers_reply) {
  // Bus health and row freshness are independent proofs: a
  // reply for another register keeps the bus healthy while the
  // comfort row ages on its own schedule.
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  c.reply_seen(80000);  // some other register answered at t=80000
  // Row age 79000 (< 90 s) and bus age 1000: allowed.
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 80000).ok);
  FakeWriteCore c2;
  c2.receive_comfort_reply(row400a(), 1000);
  c2.reply_seen(20000);  // another register answered at t=20000
  // Row age 84000 (< 90 s) but bus age 65000: bus gate refuses.
  WriteOutcome bad = c2.write_comfort(kActivityManual, 72, -1, -1, 85000);
  CHECK(!bad.ok);
  CHECK_EQ(reason(bad.reason), reason(WriteReason::kBusUnhealthy));
}

// ---- Guard reasons are distinct, first failure wins ---------

TEST(write_guard_reasons_distinct_per_guard) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // Range: heat below 40, heat above 99, cool out of range,
  // fan above 3, activity above 4, mode above 4.
  CHECK_EQ(reason(c.write_comfort(kActivityManual, 39, -1, -1, 5000).reason),
           reason(WriteReason::kRange));
  CHECK_EQ(reason(c.write_comfort(kActivityManual, 100, -1, -1, 5000).reason),
           reason(WriteReason::kRange));
  CHECK_EQ(reason(c.write_comfort(kActivityManual, -1, 100, -1, 5000).reason),
           reason(WriteReason::kRange));
  CHECK_EQ(reason(c.write_comfort(kActivityManual, -1, -1, 4, 5000).reason),
           reason(WriteReason::kRange));
  CHECK_EQ(reason(c.write_comfort(5, 72, -1, -1, 5000).reason), reason(WriteReason::kRange));
  CHECK_EQ(reason(c.write_sysctrl(5, 5000).reason), reason(WriteReason::kRange));
  // Range boundaries are writable: heat 40 and 99, fan 3.
  CHECK(c.write_comfort(kActivityManual, 40, -1, -1, 5000).ok);
  FakeWriteCore c2;
  c2.receive_comfort_reply(row400a(), 1000);
  CHECK(c2.write_comfort(kActivityManual, -1, 99, -1, 5000).ok);
  FakeWriteCore c3;
  c3.receive_comfort_reply(row400a(), 1000);
  CHECK(c3.write_comfort(kActivityManual, -1, -1, 3, 5000).ok);
}

TEST(write_guard_order_first_failure_wins) {
  // Range is checked before the row lookup: out-of-range with
  // no row cached is a range refusal, not a no-row refusal.
  FakeWriteCore empty;
  CHECK_EQ(reason(empty.write_comfort(5, 72, -1, -1, 1000).reason),
           reason(WriteReason::kRange));
  CHECK_EQ(reason(empty.write_sysctrl(5, 1000).reason), reason(WriteReason::kRange));
  // Stale cache beats an unhealthy bus (cache is guard 4, bus 7).
  FakeWriteCore stale_bus;
  stale_bus.receive_comfort_reply(row400a(), 1000);
  CHECK_EQ(reason(stale_bus.write_comfort(kActivityManual, 72, -1, -1, 100000).reason),
           reason(WriteReason::kStaleCache));
  // Deadband beats an unhealthy bus and the rate limit.
  FakeWriteCore dead_bus;
  dead_bus.receive_comfort_reply(row400a(), 1000);
  // Manual pair is 71/76; heat 74 breaks it (74/76 < +3).
  CHECK_EQ(reason(dead_bus.write_comfort(kActivityManual, 74, -1, -1, 65000).reason),
           reason(WriteReason::kDeadband));
  // The same deadband pair is refused even with the rate limit
  // also tripped: write once, then try the bad pair at +5 s.
  FakeWriteCore dead_rate;
  dead_rate.receive_comfort_reply(row400a(), 1000);
  CHECK(dead_rate.write_comfort(kActivityManual, 72, -1, -1, 10000).ok);
  CHECK_EQ(reason(dead_rate.write_comfort(kActivityManual, 74, -1, -1, 15000).reason),
           reason(WriteReason::kDeadband));
  // Bus health beats the rate limit: write at t=61000 (bus age
  // exactly 60000, healthy), then at t=70000 the bus is
  // unhealthy AND the rate limit is tripped — bus wins.
  FakeWriteCore bus_rate;
  bus_rate.receive_comfort_reply(row400a(), 1000);
  CHECK(bus_rate.write_comfort(kActivityManual, 72, -1, -1, 61000).ok);
  CHECK_EQ(reason(bus_rate.write_comfort(kActivityManual, 73, -1, -1, 70000).reason),
           reason(WriteReason::kBusUnhealthy));
  // Sysctrl order: stale cache beats an unhealthy bus.
  FakeWriteCore s_stale_bus;
  s_stale_bus.receive_sysctrl_reply(row4605(), 1000);
  CHECK_EQ(reason(s_stale_bus.write_sysctrl(kModeHeat, 100000).reason),
           reason(WriteReason::kStaleCache));
}

TEST(write_equality_noop_beats_later_guards) {
  // The no-op check sits before the deadband, bus-health and
  // rate-limit guards: writing the bytes the row already holds
  // succeeds with no frame even when every later guard would
  // refuse a real change.
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 10000).ok);  // stamps the rate limiter
  // Bus now unhealthy (last reply 60 s+ ago) and rate-limited:
  // the identical pair is still a successful no-op.
  WriteOutcome noop = c.write_comfort(kActivityManual, 72, 76, 0, 70000);
  CHECK(noop.ok);
  CHECK_EQ(reason(noop.reason), reason(WriteReason::kNoop));
  CHECK(!noop.queued);
  CHECK_EQ(c.queued.size(), 1u);  // still only the first frame
  // Same for the mode write: same mode, unhealthy bus, no frame.
  FakeWriteCore s;
  s.receive_sysctrl_reply(row4605(), 1000);  // golden row is Off
  CHECK(s.write_sysctrl(kModeHeat, 10000).ok);
  WriteOutcome snoop = s.write_sysctrl(kModeHeat, 70000);
  CHECK(snoop.ok);
  CHECK_EQ(reason(snoop.reason), reason(WriteReason::kNoop));
  CHECK(!snoop.queued);
}

TEST(write_vacuous_noop_needs_no_row) {
  // Requesting no byte at all succeeds even with nothing cached.
  FakeWriteCore c;
  WriteOutcome w = c.write_comfort(kActivityManual, -1, -1, -1, 1000);
  CHECK(w.ok);
  CHECK_EQ(reason(w.reason), reason(WriteReason::kNoop));
  CHECK(!w.queued);
}

TEST(write_deadband_exempt_path) {
  // The nursery switch-off reset in Heat/Cool mode writes one
  // active setpoint and leaves the inert byte wherever it sits:
  // deadband_exempt bypasses the pair guard for that write only.
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // Manual pair 71/76; heat 74 alone breaks the gap.
  CHECK_EQ(reason(c.write_comfort(kActivityManual, 74, -1, -1, 5000).reason),
           reason(WriteReason::kDeadband));
  FakeWriteCore c2;
  c2.receive_comfort_reply(row400a(), 1000);
  WriteOutcome exempt = c2.write_comfort(kActivityManual, 74, -1, -1, 5000, true);
  CHECK(exempt.ok);
  CHECK(exempt.queued);
  CHECK_EQ(comfort_heat_f(c2.comfort_row, kActivityManual), 74);
  CHECK_EQ(comfort_cool_f(c2.comfort_row, kActivityManual), 76);  // inert byte untouched
}

// ---- Duplicate writes / rapid successive writes -------------

TEST(write_duplicate_pair_is_noop_without_frame_or_budget) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  WriteOutcome w1 = c.write_comfort(kActivityManual, 72, 76, -1, 10000);
  CHECK(w1.ok);
  CHECK(w1.queued);
  // The identical pair 5 s later: no-op, no frame, and the
  // rate-limit stamp is NOT consumed by the duplicate...
  WriteOutcome dup = c.write_comfort(kActivityManual, 72, 76, -1, 15000);
  CHECK(dup.ok);
  CHECK_EQ(reason(dup.reason), reason(WriteReason::kNoop));
  CHECK(!dup.queued);
  CHECK_EQ(c.queued.size(), 1u);
  // ...so a real change is still refused 9.9 s after the first
  // write and allowed exactly 10 s after it.
  CHECK_EQ(reason(c.write_comfort(kActivityManual, 73, -1, -1, 19900).reason),
           reason(WriteReason::kRateLimit));
  CHECK(c.write_comfort(kActivityManual, 73, -1, -1, 20000).ok);
}

TEST(write_duplicate_mode_is_noop) {
  FakeWriteCore c;
  c.receive_sysctrl_reply(row4605(), 1000);  // golden row is Off
  CHECK(c.write_sysctrl(kModeHeat, 10000).ok);
  WriteOutcome dup = c.write_sysctrl(kModeHeat, 15000);
  CHECK(dup.ok);
  CHECK_EQ(reason(dup.reason), reason(WriteReason::kNoop));
  CHECK(!dup.queued);
  CHECK_EQ(c.queued.size(), 1u);
}

TEST(write_rapid_successive_writes_only_first_queues) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // A burst of changing writes 1 s apart: only the first queues.
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 10000).ok);
  for (int t = 11000; t <= 19000; t += 1000) {
    WriteOutcome w = c.write_comfort(kActivityManual, 73, -1, -1, (uint32_t) t);
    CHECK(!w.ok);
    CHECK_EQ(reason(w.reason), reason(WriteReason::kRateLimit));
  }
  CHECK_EQ(c.queued.size(), 1u);
  // The next window opens exactly 10 s after the accepted write.
  CHECK(c.write_comfort(kActivityManual, 73, -1, -1, 20000).ok);
  CHECK_EQ(c.queued.size(), 2u);
}

TEST(write_rapid_identical_burst_all_noops_after_first) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  CHECK(c.write_comfort(kActivityManual, 72, 76, -1, 10000).ok);
  for (int t = 10100; t <= 10900; t += 100) {
    WriteOutcome w = c.write_comfort(kActivityManual, 72, 76, -1, (uint32_t) t);
    CHECK(w.ok);
    CHECK_EQ(reason(w.reason), reason(WriteReason::kNoop));
    CHECK(!w.queued);
  }
  CHECK_EQ(c.queued.size(), 1u);
}

// ---- Full-row RMW preservation ------------------------------

TEST(write_rmw_preserves_untouched_bytes) {
  // Bytes 3..6 of every entry are the wall's own data: the
  // codec never touches them, and a write must carry them back
  // verbatim. Seed them with distinct sentinels per entry.
  std::vector<uint8_t> orig = row400a();
  for (uint8_t a = 0; a < kComfortActivityCount; a++)
    for (size_t j = 3; j < kComfortEntrySize; j++)
      orig[a * kComfortEntrySize + j] = (uint8_t) (0xA0 + a * 8 + j);
  FakeWriteCore c;
  c.receive_comfort_reply(orig, 1000);
  WriteOutcome w = c.write_comfort(kActivityManual, 72, -1, -1, 5000);
  CHECK(w.ok);
  CHECK_EQ(c.queued.size(), 1u);
  // The queued payload is the header + the whole row, with
  // exactly one byte moved (manual heat 28: 71 -> 72).
  std::vector<uint8_t> want = {0x00, 0x40, 0x0A};
  want.insert(want.end(), orig.begin(), orig.end());
  want[3 + 28] = 72;
  CHECK_BYTES(c.queued[0], want);
  // The write-through cache holds the same row.
  CHECK_BYTES(c.comfort_row, std::vector<uint8_t>(want.begin() + 3, want.end()));
  // A fan-only write moves only the fan byte, pair untouched.
  FakeWriteCore c2;
  c2.receive_comfort_reply(orig, 1000);
  CHECK(c2.write_comfort(kActivityHome, -1, -1, 2, 5000).ok);
  std::vector<uint8_t> want2 = orig;
  want2[2] = 2;
  CHECK_BYTES(c2.comfort_row, want2);
  // A home-activity write never touches the manual slot.
  FakeWriteCore c3;
  c3.receive_comfort_reply(orig, 1000);
  CHECK(c3.write_comfort(kActivityHome, 70, 78, -1, 5000).ok);
  CHECK_EQ(c3.comfort_row[28], orig[28]);
  CHECK_EQ(c3.comfort_row[29], orig[29]);
  CHECK_EQ(c3.comfort_row[30], orig[30]);
}

TEST(write_sysctrl_rmw_preserves_row_and_payload_shape) {
  std::vector<uint8_t> orig = row4605();
  FakeWriteCore c;
  c.receive_sysctrl_reply(orig, 1000);
  WriteOutcome w = c.write_sysctrl(kModeHeat, 5000);
  CHECK(w.ok);
  std::vector<uint8_t> want = {0x00, 0x46, 0x05};
  want.insert(want.end(), orig.begin(), orig.end());
  want[3 + 8] = kModeHeat;  // only byte 8 moves
  CHECK_BYTES(c.queued[0], want);
  CHECK_EQ(c.queued[0].size(), 38u);  // 3-byte header + 35-byte row
  CHECK_BYTES(c.sysctrl_row, std::vector<uint8_t>(want.begin() + 3, want.end()));
}

// ---- Short / empty 4605 rows: refused (P0 N1 fixed, owner-approved) ------

TEST(sysctrl_short_rows_9_to_34_are_refused) {
  // N1 fixed: only the exact 35-byte row is written. A 9-byte (or
  // 17, or 34) cached row used to go out short, and the wall then
  // zero-fills the fields the frame does not cover
  // (WRITE-4605-SEMANTICS §1).
  for (size_t len : {9u, 17u, 34u}) {
    std::vector<uint8_t> row = row4605();
    row.resize(len);
    CHECK_EQ(sysctrl_mode(row), 3);  // the mode byte is still readable
    std::vector<uint8_t> copy = row;
    CHECK(!sysctrl_with_mode(copy, kModeHeat));
    CHECK_BYTES(copy, row);  // refused: the row is left untouched
    FakeWriteCore c;
    c.receive_sysctrl_reply(row, 1000);
    WriteOutcome w = c.write_sysctrl(kModeHeat, 5000);
    CHECK(!w.ok);
    CHECK(!w.queued);
    CHECK_EQ(reason(w.reason), reason(WriteReason::kNoRow));
    CHECK_EQ(c.queued.size(), 0u);
  }
}

TEST(sysctrl_current_rows_up_to_8_bytes_refused) {
  for (size_t len = 0; len <= 8; len++) {
    std::vector<uint8_t> row(len, 0);
    CHECK_EQ(sysctrl_mode(row), -1);
    CHECK(!sysctrl_with_mode(row, kModeHeat));
    FakeWriteCore c;
    c.receive_sysctrl_reply(row, 1000);
    WriteOutcome w = c.write_sysctrl(kModeHeat, 5000);
    CHECK(!w.ok);
    CHECK_EQ(reason(w.reason), reason(WriteReason::kNoRow));
  }
}

TEST(comfort_overlong_row_is_refused) {
  // N1 fixed (400A side, owner-approved): the usability check is
  // the exact 35-byte layout, so a 36-byte row is unusable and is
  // never read-modify-written back whole.
  std::vector<uint8_t> row = row400a();
  row.push_back(0x00);
  CHECK(!comfort_row_usable(row, kActivityManual));
  CHECK_EQ(comfort_heat_f(row, kActivityManual), -1);
  std::vector<uint8_t> copy = row;
  ComfortApplyResult r = comfort_apply(copy, kActivityManual, 72, -1, -1);
  CHECK(!r.changed);
  CHECK_BYTES(copy, row);
  // A 34-byte row is unusable (the manual slot is incomplete).
  std::vector<uint8_t> short_row = row400a();
  short_row.pop_back();
  CHECK(!comfort_row_usable(short_row, kActivityManual));
  CHECK_EQ(comfort_heat_f(short_row, kActivityManual), -1);
  // The exact layout still works.
  CHECK(comfort_row_usable(row400a(), kActivityManual));
  CHECK_EQ(comfort_heat_f(row400a(), kActivityManual), 71);
}

// ---- Fan ownership interplay with write refusals ------------
// (test_circulation.cpp pins the circ machine itself; these pin
// the shared write-core underneath it: the circulation start
// and stop are fan-only comfort writes, so they share the
// comfort rate limiter, the 90 s cache gate and the bus gate.)

TEST(circ_start_shares_comfort_rate_limit) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);  // manual fan Auto
  // A steering pair write at t=10000 consumes the comfort budget.
  CHECK(c.write_comfort(kActivityManual, 72, -1, -1, 10000).ok);
  // Circulation wants to start at t=15000: circ_step asks for
  // a LOW write, but the shared rate limiter refuses it, so no
  // ownership is claimed.
  CircDecision d = circ_step(true, kFanAuto, false, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteLow);
  WriteOutcome start = c.write_comfort(kActivityManual, -1, -1, kFanLow, 15000);
  CHECK(!start.ok);
  CHECK_EQ(reason(start.reason), reason(WriteReason::kRateLimit));
  bool owned = false;  // refused start claims nothing
  CHECK(!owned);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanAuto);
  // At t=20000 the budget opens: the start is accepted and
  // ownership is claimed (the accepted write is the claim).
  WriteOutcome start2 = c.write_comfort(kActivityManual, -1, -1, kFanLow, 20000);
  CHECK(start2.ok);
  owned = true;
  CHECK(owned);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanLow);
}

TEST(circ_start_refused_by_stale_cache_claims_nothing) {
  FakeWriteCore c;
  c.receive_comfort_reply(row400a(), 1000);
  // 91 s after the reply the row is stale: the start is refused
  // for the cache, not the rate limit, and claims nothing.
  CircDecision d = circ_step(true, kFanAuto, false, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteLow);
  WriteOutcome start = c.write_comfort(kActivityManual, -1, -1, kFanLow, 92000);
  CHECK(!start.ok);
  CHECK_EQ(reason(start.reason), reason(WriteReason::kStaleCache));
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanAuto);
}

TEST(circ_stop_refused_by_stale_cache_keeps_ownership_and_retries) {
  // Owned, our Low on the byte, window closed: the machine asks
  // for the AUTO restore.
  std::vector<uint8_t> row = row400a();
  row[30] = kFanLow;  // manual fan Low
  FakeWriteCore c;
  c.receive_comfort_reply(row, 1000);
  bool owned = true;
  CircDecision d = circ_step(false, kFanLow, owned, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteAuto);
  // 91 s after the reply the cache is stale: the stop is refused
  // for the cache — ownership is kept and the wall stays Low.
  WriteOutcome stop = c.write_comfort(kActivityManual, -1, -1, kFanAuto, 92000);
  CHECK(!stop.ok);
  CHECK_EQ(reason(stop.reason), reason(WriteReason::kStaleCache));
  CHECK(owned);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanLow);
  // A fresh reply re-stamps the row; the retry restores AUTO
  // and only then is ownership released.
  c.receive_comfort_reply(c.comfort_row, 92000);
  CircDecision d2 = circ_step(false, kFanLow, owned, false, CircAction::kNone, -1);
  CHECK_EQ((int) d2.action, (int) CircAction::kWriteAuto);
  WriteOutcome stop2 = c.write_comfort(kActivityManual, -1, -1, kFanAuto, 92000);
  CHECK(stop2.ok);
  owned = false;
  CHECK(!owned);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanAuto);
}

TEST(circ_pair_write_while_owned_preserves_fan_byte_and_ownership) {
  // While circulation owns the byte, a steering pair write must
  // not touch the fan byte and must not disturb ownership: the
  // write-core knows nothing about ownership, the RMW carries
  // the Low back verbatim.
  std::vector<uint8_t> row = row400a();
  row[30] = kFanLow;
  FakeWriteCore c;
  c.receive_comfort_reply(row, 1000);
  bool owned = true;
  WriteOutcome w = c.write_comfort(kActivityManual, 72, -1, -1, 10000);
  CHECK(w.ok);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanLow);
  CHECK(owned);
  // Window ends: the machine still asks for the AUTO restore,
  // because ownership survived the pair write.
  CircDecision d = circ_step(false, kFanLow, owned, false, CircAction::kNone, -1);
  CHECK_EQ((int) d.action, (int) CircAction::kWriteAuto);
  CHECK(c.write_comfort(kActivityManual, -1, -1, kFanAuto, 20000).ok);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanAuto);
}

TEST(circ_fan_only_write_skips_deadband_on_bad_stored_pair) {
  // The wall may hold a pair that breaks the gap (it did not
  // come from us); a fan-only write must not be refused for it
  // — the deadband guard engages only when the write changes
  // the heat or cool byte.
  std::vector<uint8_t> row = row400a();
  row[28] = 76;  // manual pair 76/76: cool < heat + 3
  row[29] = 76;
  FakeWriteCore c;
  c.receive_comfort_reply(row, 1000);
  WriteOutcome w = c.write_comfort(kActivityManual, -1, -1, kFanLow, 5000);
  CHECK(w.ok);
  CHECK(w.queued);
  CHECK_EQ(comfort_heat_f(c.comfort_row, kActivityManual), 76);
  CHECK_EQ(comfort_cool_f(c.comfort_row, kActivityManual), 76);
  CHECK_EQ(comfort_fan(c.comfort_row, kActivityManual), kFanLow);
  // The same row refuses a pair write that would keep the bad gap.
  FakeWriteCore c2;
  c2.receive_comfort_reply(row, 1000);
  CHECK_EQ(reason(c2.write_comfort(kActivityManual, 77, -1, -1, 5000).reason),
           reason(WriteReason::kDeadband));
}
