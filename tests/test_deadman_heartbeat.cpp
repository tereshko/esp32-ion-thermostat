#include "framework.h"
#include "infinitesp_core.h"

using infinitesp_core::Clock64;
using infinitesp_core::deadman_heartbeat_age_seconds;

TEST(deadman_heartbeat_requires_a_receipt_since_boot) {
  CHECK_EQ(deadman_heartbeat_age_seconds(3600000, UINT64_MAX), -1);
  CHECK_EQ(deadman_heartbeat_age_seconds(1000, 2000), -1);
  CHECK_EQ(deadman_heartbeat_age_seconds(0, 0), 0);
}

TEST(deadman_heartbeat_expires_at_elapsed_limit_even_after_wall_clock_moves_back) {
  constexpr uint64_t receipt = 5000;
  constexpr uint64_t limit_ms = 3600000;
  constexpr int wall_epoch_at_receipt = 1800000000;
  constexpr int wall_epoch_after_jump = wall_epoch_at_receipt - 300;
  CHECK(wall_epoch_after_jump - wall_epoch_at_receipt < 0);
  CHECK_EQ(deadman_heartbeat_age_seconds(receipt + limit_ms - 1, receipt), 3599);
  CHECK_EQ(deadman_heartbeat_age_seconds(receipt + limit_ms, receipt), 3600);
  const uint64_t fresh_receipt = receipt + limit_ms + 1000;
  CHECK_EQ(deadman_heartbeat_age_seconds(fresh_receipt, fresh_receipt), 0);
}

TEST(deadman_heartbeat_age_survives_millis_wrap) {
  Clock64 clock;
  const uint64_t receipt = clock.extend(0xFFFFFF00u);
  CHECK_EQ(deadman_heartbeat_age_seconds(clock.extend(0x000002E8u), receipt), 1);
}
