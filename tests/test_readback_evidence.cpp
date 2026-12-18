#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

static std::vector<uint8_t> comfort(int heat = 70, int cool = 76, int fan = 0) {
  std::vector<uint8_t> row(kComfortRowSize);
  for (size_t i = 0; i < row.size(); i += kComfortEntrySize) {
    row[i] = 70;
    row[i + 1] = 76;
  }
  row[28] = heat;
  row[29] = cool;
  row[30] = fan;
  return row;
}

TEST(fan_confirmation_belongs_to_the_reply_bytes) {
  ComfortReadback evidence;
  evidence.observe(comfort());
  const auto queued = evidence.generation();
  evidence.observe(comfort(70, 76, 0));
  auto optimistic_cache = comfort(70, 76, 1);
  CHECK_EQ(comfort_fan(optimistic_cache, 4), 1);
  CHECK(!evidence.fan_since(queued, 4, 1));
  CHECK_EQ(evidence.fan(4), 0);
  auto partial = optimistic_cache;
  partial.resize(31);
  evidence.observe(partial);
  CHECK(!evidence.fan_since(queued, 4, 1));
  evidence.observe(optimistic_cache);
  CHECK(evidence.fan_since(queued, 4, 1));
  CHECK(!evidence.fan_since(evidence.generation(), 4, 1));
}

TEST(deadman_settles_requested_baseline_before_safe_band_early_exit) {
  ComfortReadback evidence;
  evidence.observe(comfort(73, 78));
  auto queued = evidence.generation();
  CHECK(deadman_baseline_action(false, false, false, evidence.heat(4), evidence.cool(4), 68, 78) ==
        DeadmanBaselineAction::kWrite);
  CHECK(deadman_baseline_action(true, false, true, evidence.heat(4), evidence.cool(4), 68, 78) ==
        DeadmanBaselineAction::kWait);
  evidence.observe(comfort(68, 78));
  CHECK(deadman_baseline_action(true, evidence.pair_since(queued, 4, 68, 78), false,
                                evidence.heat(4), evidence.cool(4), 68, 78) ==
        DeadmanBaselineAction::kSettled);
  CHECK(deadman_baseline_action(false, true, false, evidence.heat(4), evidence.cool(4), 68, 78) ==
        DeadmanBaselineAction::kWait);
  queued = evidence.generation();  // a fresh outage cannot inherit an earlier reply
  CHECK(!evidence.pair_since(queued, 4, 68, 78));
  evidence.observe(comfort(73, 78));
  CHECK(deadman_baseline_action(false, evidence.pair_since(queued, 4, 68, 78), false,
                                evidence.heat(4), evidence.cool(4), 68, 78) ==
        DeadmanBaselineAction::kWrite);
}

TEST(comfort_repeat_requires_valid_served_base_even_when_target_bytes_exist) {
  const auto written = comfort(72, 76);
  auto served = comfort(70, 80);
  std::vector<uint8_t> repeat;
  served.resize(31);
  CHECK(build_comfort_repeat(served, written, 4, kVerifyMaskHeat, false, repeat) ==
        RowValidation::kBadSize);
  CHECK(repeat.empty());
  served = comfort(0, 80);
  CHECK(build_comfort_repeat(served, written, 4, kVerifyMaskHeat, false, repeat) ==
        RowValidation::kBadSetpoint);
  CHECK(repeat.empty());
  served = comfort(70, 80);
  CHECK(build_comfort_repeat(served, written, 4, kVerifyMaskHeat, false, repeat) == RowValidation::kOk);
  CHECK_EQ(comfort_heat_f(repeat, 4), 72);
  CHECK_EQ(comfort_cool_f(repeat, 4), 80);
}

TEST(sysctrl_repeat_requires_valid_served_base_even_when_mode_byte_exists) {
  std::vector<uint8_t> written(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
  written[kSysctrlModeOffset] = 1;
  auto served = written;
  std::vector<uint8_t> repeat;
  served.resize(9);
  CHECK(build_sysctrl_repeat(served, written, repeat) == RowValidation::kBadSize);
  CHECK(repeat.empty());
  served = written;
  served[kSysctrlModeOffset] = 9;
  CHECK(build_sysctrl_repeat(served, written, repeat) == RowValidation::kBadMode);
  CHECK(repeat.empty());
  served[kSysctrlModeOffset] = 2;
  served[21] ^= 1;
  CHECK(build_sysctrl_repeat(served, written, repeat) == RowValidation::kOk);
  CHECK_EQ(repeat[kSysctrlModeOffset], 1);
  CHECK_EQ(repeat[21], served[21]);
}
