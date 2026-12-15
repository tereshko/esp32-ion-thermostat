// Post-write read-back (R2, 2026-12-15): the repeat decision.
// This dialect has no write ACK, so the next poll reply is the
// only proof a 400A/4605 row write landed — and the ONLY trigger
// for a repeat. A queued row write is sent exactly once (no blind
// retransmits); it is repeated only when the verifying reply does
// not contain the written bytes, at most once per 45 s per row.
//
// These tests pin the pure decisions in infinitesp_core.h —
// which bytes count as the write's proof (the mask), the
// masked comparison itself, the 45 s repeat throttle, and the
// rule that a stale OK never blesses a newer, still-unverified
// write. The component wiring (arming, re-queueing, the YAML
// ownership/dead-man gates) is covered by the host scenario
// (tests/host/run_host_tests.py, scenario 4).
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static std::vector<uint8_t> row400a() {
  return std::vector<uint8_t>(kRow400A_20261030, kRow400A_20261030 + sizeof(kRow400A_20261030));
}
static std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

// The golden 400A row's manual entry (activity 4, bytes 28-30)
// is heat 71 / cool 76 / fan 0 (AUTO).

// ---- The mask: only the bytes the write changed are its proof --

TEST(verify_mask_pair_write) {
  auto old_row = row400a();
  auto new_row = old_row;
  CHECK(comfort_apply(new_row, 4, 74, 77, -1).changed);
  CHECK_EQ(comfort_verify_mask(old_row, new_row, 4),
           (int) (kVerifyMaskHeat | kVerifyMaskCool));
}

TEST(verify_mask_fan_only_write) {
  auto old_row = row400a();
  auto new_row = old_row;
  CHECK(comfort_apply(new_row, 4, -1, -1, 1).changed);
  CHECK_EQ(comfort_verify_mask(old_row, new_row, 4), (int) kVerifyMaskFan);
}

TEST(verify_mask_single_byte_write) {
  auto old_row = row400a();
  auto new_row = old_row;
  CHECK(comfort_apply(new_row, 4, 74, -1, -1).changed);
  CHECK_EQ(comfort_verify_mask(old_row, new_row, 4), (int) kVerifyMaskHeat);
}

TEST(verify_mask_noop_is_empty) {
  auto old_row = row400a();
  auto new_row = old_row;
  CHECK(!comfort_apply(new_row, 4, 71, 76, 0).changed);  // already holds the bytes
  CHECK_EQ(comfort_verify_mask(old_row, new_row, 4), 0);
}

TEST(verify_mask_short_row_is_empty) {
  auto old_row = row400a();
  std::vector<uint8_t> short_row(old_row.begin(), old_row.begin() + 30);
  CHECK_EQ(comfort_verify_mask(old_row, short_row, 4), 0);
  CHECK_EQ(comfort_verify_mask(short_row, old_row, 4), 0);
}

// ---- The comparison: live bytes must not read as a failed write --

TEST(verify_match_fan_only_ignores_setpoint_drift) {
  // A fan-only write (mask = fan): the wall moved the pair after
  // our RMW base was read — that is not our write failing.
  auto written = row400a();
  CHECK(comfort_apply(written, 4, -1, -1, 1).changed);
  auto served = written;
  served[28] = 72;  // heat moved at the wall
  served[29] = 80;  // cool moved at the wall
  CHECK(comfort_entry_matches(served, written, 4, kVerifyMaskFan));
  // ...but the fan byte itself must match.
  served[30] = 0;
  CHECK(!comfort_entry_matches(served, written, 4, kVerifyMaskFan));
}

TEST(verify_match_pair_write_ignores_fan_drift) {
  // A pair write (mask = heat|cool): the wall's fan byte may move.
  auto written = row400a();
  CHECK(comfort_apply(written, 4, 74, 77, -1).changed);
  auto served = written;
  served[30] = 2;  // fan moved at the wall
  CHECK(comfort_entry_matches(served, written, 4, kVerifyMaskHeat | kVerifyMaskCool));
  // ...but either setpoint byte must match.
  served[28] = 70;
  CHECK(!comfort_entry_matches(served, written, 4, kVerifyMaskHeat | kVerifyMaskCool));
  served[28] = 74;
  served[29] = 74;
  CHECK(!comfort_entry_matches(served, written, 4, kVerifyMaskHeat | kVerifyMaskCool));
}

TEST(verify_match_other_activity_drift_is_not_a_mismatch) {
  // Another activity's bytes are live too: a wall edit to home
  // (activity 0) must not read as our manual write failing.
  auto written = row400a();
  CHECK(comfort_apply(written, 4, 74, 77, -1).changed);
  auto served = written;
  served[0] = 68;
  served[1] = 80;
  CHECK(comfort_entry_matches(served, written, 4, kVerifyMaskHeat | kVerifyMaskCool));
}

TEST(verify_match_exact_row) {
  auto written = row400a();
  CHECK(comfort_apply(written, 4, 74, 77, 1).changed);
  CHECK(comfort_entry_matches(written, written, 4,
                              kVerifyMaskHeat | kVerifyMaskCool | kVerifyMaskFan));
}

TEST(verify_match_short_row_is_mismatch) {
  // A short row proves nothing, so it reads as a mismatch (the
  // repeat path, not the verified one).
  auto written = row400a();
  CHECK(comfort_apply(written, 4, 74, 77, -1).changed);
  std::vector<uint8_t> short_served(written.begin(), written.begin() + 30);
  CHECK(!comfort_entry_matches(short_served, written, 4, kVerifyMaskHeat | kVerifyMaskCool));
  CHECK(!comfort_entry_matches(std::vector<uint8_t>(), written, 4,
                               kVerifyMaskHeat | kVerifyMaskCool));
  std::vector<uint8_t> short_written(written.begin(), written.begin() + 30);
  CHECK(!comfort_entry_matches(written, short_written, 4, kVerifyMaskHeat | kVerifyMaskCool));
}

TEST(verify_match_empty_mask_matches_anything_full) {
  // A no-op arms nothing in the component, but the predicate
  // itself is vacuous for an empty mask.
  auto row = row400a();
  CHECK(comfort_entry_matches(row, row, 4, 0));
}

// ---- 4605: byte 8 only --

TEST(verify_match_sysctrl_byte8_only) {
  auto written = row4605();
  CHECK(sysctrl_with_mode(written, 1));  // off (3) -> heat (1)
  auto served = written;
  served[21] = 0x99;  // live byte flaps
  served[0] = 0x02;   // another live byte moves
  CHECK(sysctrl_mode_matches(served, written));
  served[8] = 3;  // the wall still serves off
  CHECK(!sysctrl_mode_matches(served, written));
}

TEST(verify_match_sysctrl_short_row_is_mismatch) {
  auto written = row4605();
  CHECK(sysctrl_with_mode(written, 1));
  std::vector<uint8_t> short_served(written.begin(), written.begin() + 8);
  CHECK(!sysctrl_mode_matches(short_served, written));
  CHECK(!sysctrl_mode_matches(written, short_served));
}

// ---- The throttle: at most one repeat per 45 s per row --

TEST(verify_repeat_due_first_repeat_always) {
  // last == 0 means the row has never been repeated.
  CHECK(verify_repeat_due(1000, 0, 45000));
  CHECK(verify_repeat_due(45000, 0, 45000));
}

TEST(verify_repeat_due_throttle_window) {
  CHECK(!verify_repeat_due(1000 + 44999, 1000, 45000));  // 1 ms too soon
  CHECK(verify_repeat_due(1000 + 45000, 1000, 45000));   // exactly 45 s
  CHECK(verify_repeat_due(1000 + 90000, 1000, 45000));   // well past
}

TEST(verify_repeat_due_millis_wrap) {
  // Unsigned subtraction keeps the age correct across the
  // 49-day millis() wrap: last just before the wrap, now just
  // after it.
  uint32_t last = 0xFFFFFF00u;              // 256 ms before the wrap
  CHECK(!verify_repeat_due(44000, last, 45000));  // 44,296 ms elapsed
  CHECK(verify_repeat_due(45000, last, 45000));   // 45,296 ms elapsed
}

// ---- The stale-OK rule: only the armed write's own verdict counts --

TEST(verify_currently_ok_needs_its_own_completion) {
  // The verification that matched belongs to the armed write.
  CHECK(verify_currently_ok(true, 5, 5));
  // A newer write was armed after that OK: the old OK must not
  // bless it — the dead-man would otherwise mark an outage
  // handled, and circulation would claim a LOW, on a write the
  // wall never served.
  CHECK(!verify_currently_ok(true, 6, 5));
  // A completed mismatch never counts, even for its own arming.
  CHECK(!verify_currently_ok(false, 5, 5));
  // Nothing ever armed: no OK to count.
  CHECK(!verify_currently_ok(false, 0, 0));
  CHECK(!verify_currently_ok(true, 0, 0));
}
