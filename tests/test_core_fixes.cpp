// Core fixes from the 2026-12-15 chat-log review: N1 (exact 35-byte rows),
// N6 (64-bit freshness clock), N2/N4 (TX-time verdict for queued guarded
// writes). KB_N1_* / KB_N6_* moved here from tests/known_bugs/ once fixed.
#include <cstdint>
#include <vector>

#include "framework.h"
#include "infinitesp_core.h"
#include "vectors/vectors.h"

using namespace infinitesp_core;

namespace {

std::vector<uint8_t> row4605() {
  return std::vector<uint8_t>(kRow4605_Original, kRow4605_Original + sizeof(kRow4605_Original));
}

}  // namespace

TEST(KB_N1_sysctrl_with_mode_refuses_short_row) {
  std::vector<uint8_t> nine = row4605();
  nine.resize(9);
  CHECK(!sysctrl_with_mode(nine, kModeHeat));

  std::vector<uint8_t> almost = row4605();
  almost.pop_back();  // 34 bytes
  CHECK(!sysctrl_with_mode(almost, kModeHeat));
}

TEST(KB_N1_sysctrl_with_mode_refuses_long_row) {
  std::vector<uint8_t> longer = row4605();
  longer.push_back(0x00);  // 36 bytes
  CHECK(!sysctrl_with_mode(longer, kModeHeat));
}

TEST(KB_N1_comfort_row_requires_exact_layout) {
  std::vector<uint8_t> row(kRow400A_20261030, kRow400A_20261030 + sizeof(kRow400A_20261030));
  row.push_back(0x00);
  CHECK(!comfort_row_usable(row, kActivityManual));
}

TEST(n1_exact_rows_still_accepted_and_mode_byte_only_changes) {
  std::vector<uint8_t> row = row4605();
  CHECK_EQ(row.size(), kSysctrlRowSize);
  std::vector<uint8_t> copy = row;
  CHECK(sysctrl_with_mode(copy, kModeHeat));
  for (size_t i = 0; i < row.size(); i++)
    if (i != kSysctrlModeOffset)
      CHECK_EQ(copy[i], row[i]);
  CHECK_EQ(copy[kSysctrlModeOffset], (uint8_t) kModeHeat);
}

TEST(KB_N6_stale_stamp_after_millis_wrap_is_not_fresh) {
  uint64_t stamp = 10000;
  uint64_t now = stamp + (uint64_t(1) << 32) + 1000;
  CHECK(!cache_is_fresh(true, now, stamp, 90000));
}

TEST(n6_clock64_counts_millis_wraps) {
  Clock64 c;
  CHECK_EQ(c.extend(1000), (uint64_t) 1000);
  CHECK_EQ(c.extend(0xFFFFFFF0u), (uint64_t) 0xFFFFFFF0u);
  CHECK_EQ(c.extend(0x10u), (uint64_t(1) << 32) + 0x10u);
  CHECK_EQ(c.extend(0x20u), (uint64_t(1) << 32) + 0x20u);
  CHECK_EQ(c.extend(0xFFFFFFFFu), (uint64_t(1) << 32) + 0xFFFFFFFFu);
  CHECK_EQ(c.extend(5u), (uint64_t(2) << 32) + 5u);
}

TEST(n6_stamp_across_one_wrap_stays_fresh_and_ages_out) {
  Clock64 c;
  uint64_t stamp = c.extend(0xFFFFFFF0u);
  uint64_t now = c.extend(0x10u);  // 32 ms later, across the wrap
  CHECK_EQ(now - stamp, (uint64_t) 32);
  CHECK(cache_is_fresh(true, now, stamp, 90000));
  CHECK(!cache_is_fresh(true, now + 90001, stamp, 90000));
  CHECK(!cache_is_fresh(false, now, stamp, 90000));
}

TEST(n6_32bit_callers_keep_wraparound_semantics) {
  CHECK(cache_is_fresh(true, 0x00000010u, 0xFFFFFFF0u, 60000));
  CHECK(!cache_is_fresh(true, 0x00010000u, 0xFFFFFFF0u, 60000));
}

TEST(n6_age_ms_sat_saturates_and_never_goes_negative) {
  CHECK_EQ(age_ms_sat(5000, 1000), (uint32_t) 4000);
  CHECK_EQ(age_ms_sat(1000, 5000), (uint32_t) 0);
  CHECK_EQ(age_ms_sat(uint64_t(1) << 33, 0), (uint32_t) (UINT32_MAX - 1));  // never collides with "never"
}

TEST(n2_tx_verdict_sends_a_fresh_write_on_a_healthy_bus) {
  CHECK(write_tx_verdict(false, 500, 2000, 30000, 60000) == WriteTxVerdict::kSend);
  CHECK(write_tx_verdict(false, 30000, 60000, 30000, 60000) == WriteTxVerdict::kSend);  // boundaries pass
}

TEST(n2_tx_verdict_drops_a_write_stuck_behind_the_install_holdoff) {
  // Commissioning holdoff is up to 180 s; the row snapshot is only
  // trusted for 90 s and the guards ran at enqueue.
  CHECK(write_tx_verdict(false, 180000, 1000, 30000, 60000) == WriteTxVerdict::kDropStale);
  CHECK(write_tx_verdict(false, 30001, 1000, 30000, 60000) == WriteTxVerdict::kDropStale);
}

TEST(n4_tx_verdict_drops_when_the_thermostat_went_silent) {
  CHECK(write_tx_verdict(false, 100, 60001, 30000, 60000) == WriteTxVerdict::kDropBusDown);
  CHECK(write_tx_verdict(false, 100, UINT32_MAX, 30000, 60000) == WriteTxVerdict::kDropBusDown);
  // A retransmit (already sent once) is not judged by queue age, but a
  // dead bus still stops it.
  CHECK(write_tx_verdict(true, 120000, 1000, 30000, 60000) == WriteTxVerdict::kSend);
  CHECK(write_tx_verdict(true, 120000, 60001, 30000, 60000) == WriteTxVerdict::kDropBusDown);
}
