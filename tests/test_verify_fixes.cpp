// R2 repeat validation + verify-record fixes (PR #50, issues 1-4).
//
// Issue 2: the verify-repeat re-asserts the written bytes on top of
// the row the wall just served, bypassing the write-core's guard
// chain. These tests pin the pure gate the repeat must now pass —
// infinitesp_core::verify_repeat_row_ok: the whole repeat row must
// be a valid RMW base (R4), and the pair the repeat creates must
// keep the 3 F deadband, unless the mask does not touch the pair
// (fan-only) or the original write was deadband-exempt (nursery
// switch-off reset in Heat/Cool). The component wiring (sent flag,
// drop disarm, the YAML circ/dead-man gates) is covered by the host
// scenario (tests/host/run_host_tests.py, scenario 5) and the
// ESPHome compile; the 4605 repeat validation reuses
// sysctrl_row_valid_for_rmw, pinned by test_rmw_validation.cpp.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static int reason(RowValidation v) { return (int) v; }

// A valid Fahrenheit row: every entry heat 70 / cool 76 / fan
// auto, unstructured bytes 3-6 filled with a fixed pattern
// (same shape as test_rmw_validation.cpp's valid_row_f).
static std::vector<uint8_t> valid_row_f() {
  std::vector<uint8_t> row(kComfortRowSize, 0);
  for (uint8_t a = 0; a < kComfortActivityCount; a++) {
    size_t b = (size_t) a * kComfortEntrySize;
    row[b + 0] = 70;
    row[b + 1] = 76;
    row[b + 2] = kFanAuto;
    row[b + 3] = 0x44;
    row[b + 4] = 0x89;
    row[b + 5] = 0x1E;
    row[b + 6] = 0x1E;
  }
  return row;
}

static std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

// ---- The wall-moved-the-other-setpoint case (issue 2) ----------

TEST(repeat_row_wall_moved_cool_refused) {
  // A single-byte heat write (mask = heat): our write asked for
  // heat 74. Between attempts the wall moved cool 76 -> 75. The
  // repeat would create pair 74/75 — gap 1, which the normal path
  // refuses ("would break deadband, need cool >= heat + 3").
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[28] = 74;  // manual heat, substituted by the repeat
  repeat_row[29] = 75;  // manual cool, moved at the wall
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, false)),
           reason(RowValidation::kBadDeadband));
}

TEST(repeat_row_pair_write_preserves_pair) {
  // A pair write (mask = heat|cool) re-asserts both bytes, so the
  // pair it creates is the one the normal path already approved —
  // even when the wall moved cool meanwhile.
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[28] = 74;
  repeat_row[29] = 77;
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat | kVerifyMaskCool, false)),
           reason(RowValidation::kOk));
}

TEST(repeat_row_normal_case_ok) {
  // The ordinary repeat: served 72/83, substitute heat 74 — the
  // pair 74/83 keeps the gap, the row is a valid RMW base.
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[28] = 74;
  repeat_row[29] = 83;
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, false)),
           reason(RowValidation::kOk));
}

TEST(repeat_row_fan_only_skips_pair_check) {
  // A fan-only repeat re-asserts no setpoint, so a pair the wall
  // already holds (even one that breaks the gap) must not block
  // it — mirroring the normal path, which skips the deadband check
  // when pair_changed is false.
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[28] = 76;  // manual pair 76/77: gap 1, the wall's own
  repeat_row[29] = 77;
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskFan, false)),
           reason(RowValidation::kOk));
}

TEST(repeat_row_deadband_exempt_skips_pair_check) {
  // The nursery switch-off reset in Heat/Cool writes one active
  // setpoint and is deadband-exempt (the gap is an Auto-mode
  // concept): its repeat may create a sub-3 F pair.
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[28] = 74;
  repeat_row[29] = 75;
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, true)),
           reason(RowValidation::kOk));
}

TEST(repeat_row_pair_check_scoped_to_activity) {
  // The deadband check applies to the WRITTEN activity's pair
  // only: a gap violation in another activity (home, activity 0)
  // does not block a repeat of the manual entry.
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[0] = 76;  // home pair 76/77: gap 1
  repeat_row[1] = 77;
  repeat_row[28] = 74;  // manual pair 74/77: fine
  repeat_row[29] = 77;
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, false)),
           reason(RowValidation::kOk));
}

// ---- The repeat row must be a valid RMW base (R4) ---------------

TEST(repeat_row_glued_served_row_refused) {
  // The served row the repeat would send back whole holds an
  // embedded valid frame — refused, never repaired, even though
  // the pair itself is fine.
  std::vector<uint8_t> frame = build_frame(0x20, 0x01, 0x40, 0x01, 0x0C, {});
  std::vector<uint8_t> repeat_row = valid_row_f();
  for (size_t i = 0; i < frame.size(); i++)
    repeat_row[3 + i] = frame[i];
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, false)),
           reason(RowValidation::kGluedFrame));
}

TEST(repeat_row_exempt_still_validates_r4) {
  // Deadband-exempt skips ONLY the pair check: a glued row is
  // still refused for an exempt write.
  std::vector<uint8_t> frame = build_frame(0x20, 0x01, 0x40, 0x01, 0x0C, {});
  std::vector<uint8_t> repeat_row = valid_row_f();
  for (size_t i = 0; i < frame.size(); i++)
    repeat_row[3 + i] = frame[i];
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, true)),
           reason(RowValidation::kGluedFrame));
}

TEST(repeat_row_bad_setpoint_refused) {
  // A served setpoint outside 40-99 F (here: a zero byte where a
  // setpoint belongs) fails R4 before the pair check runs.
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row[29] = 0;
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, false)),
           reason(RowValidation::kBadSetpoint));
}

TEST(repeat_row_short_row_refused) {
  std::vector<uint8_t> repeat_row = valid_row_f();
  repeat_row.resize(30);
  CHECK_EQ(reason(verify_repeat_row_ok(repeat_row, 4, kVerifyMaskHeat, false)),
           reason(RowValidation::kBadSize));
}

// ---- The 4605 repeat reuses the SYSCTRL R4 validation -----------

TEST(repeat_row_sysctrl_valid) {
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(row4605())), reason(RowValidation::kOk));
}

TEST(repeat_row_sysctrl_bad_mode_refused) {
  // The repeat re-asserts byte 8 on top of the served row: if the
  // served row's mode byte is outside 0-4, the row must not go
  // back to the wall.
  std::vector<uint8_t> repeat_row = row4605();
  repeat_row[kSysctrlModeOffset] = 9;
  CHECK_EQ(reason(sysctrl_row_valid_for_rmw(repeat_row)), reason(RowValidation::kBadMode));
}
