#include "framework.h"
#include "infinitesp_core.h"

#include <cstdint>
#include <vector>

namespace {
using namespace infinitesp_core;

struct Hub {
  ComfortReadback wall;
  uint32_t sequence = 0;
  bool queue_writes = true;
  bool accept_writes = true;
  std::vector<uint8_t> requests;

  const ComfortReadback &comfort_readback() const { return wall; }
  uint32_t comfort_write_sequence() const { return sequence; }
  int get_compressor_state() const { return 0; }
  int get_blower_rpm() const { return 0; }

  CircDecision circ_step(bool window, int fan, bool owned, bool call, CircAction pending, int result) {
    return infinitesp_core::circ_step(window, fan, owned, call, pending, result);
  }

  bool write_activity_fan(uint8_t activity, uint8_t value) {
    CHECK_EQ(activity, 4);
    requests.push_back(value);
    if (accept_writes && queue_writes)
      sequence++;
    return accept_writes;
  }

  void reply(uint8_t fan, bool valid = true) {
    std::vector<uint8_t> row;
    for (size_t i = 0; i < kComfortRowSize / kComfortEntrySize; i++) {
      row.insert(row.end(), {70, 76, fan, 0, 0, 0, 0});
    }
    if (!valid)
      row.pop_back();
    wall.observe(row);
  }
};

struct Tick {
  Hub hub;
  Hub *infinitesp_hub = &hub;
  struct Clock {
    struct Time { uint32_t timestamp; };
    Time now() const { return {1800000000}; }
  } sntp_time;
  struct Switch { bool state = true; } fan_circ_switch, fan_enable_switch;
  struct Number { int state = 15; } fan_minutes;
  bool automations_enabled = true;
  bool fan_we_set_it = false;
  int circ_last_hour = 0;
  int circ_credit_min = 0;
  int circ_ran_min = 0;
  int circ_pending_action = 0;
  int circ_pending_fan = -1;
  uint32_t circ_pending_since = 0;
  uint32_t circ_pending_reply = 0;
  uint32_t clock_ms = 100;

  uint32_t millis() const { return clock_ms; }

  template<typename... Args>
  static void ignore_log(Args...) {}

  void run() {
#define id(x) x
#define ESP_LOGI(...) ignore_log(__VA_ARGS__)
#define ESP_LOGW(...) ignore_log(__VA_ARGS__)
#include "circulation_lambda.inc"
#undef ESP_LOGW
#undef ESP_LOGI
#undef id
  }
};

TEST(circulation_yaml_timeout_does_not_claim_user_low) {
  Tick env;
  env.hub.reply(kFanAuto);
  env.run();
  CHECK_EQ(env.circ_pending_action, 1);
  env.run();
  CHECK_EQ(env.hub.requests.size(), 1);
  CHECK(!env.fan_we_set_it);

  env.fan_circ_switch.state = false;
  env.clock_ms += 120000;
  env.run();  // The last eligible reply still says AUTO.
  CHECK_EQ(env.circ_pending_action, 0);
  CHECK(!env.fan_we_set_it);

  env.hub.reply(kFanLow);  // The user sets LOW after the timeout.
  env.clock_ms += 60000;
  env.run();
  CHECK(!env.fan_we_set_it);
  CHECK_EQ(env.hub.requests.size(), 1);  // No automatic restore to AUTO.
}

TEST(circulation_yaml_wrap_safe_timeout_can_retry_auto) {
  Tick env;
  env.clock_ms = UINT32_MAX - 100;
  env.hub.reply(kFanAuto);
  env.run();
  env.clock_ms += 119999;
  env.run();
  CHECK_EQ(env.hub.requests.size(), 1);

  env.clock_ms++;
  env.run();
  CHECK_EQ(env.hub.requests.size(), 2);
  CHECK_EQ(env.hub.requests.back(), kFanLow);
  CHECK_EQ(env.circ_pending_since, env.clock_ms);
  CHECK(!env.fan_we_set_it);
}

TEST(circulation_yaml_requires_valid_newer_readback_for_start_and_stop) {
  Tick env;
  env.hub.reply(kFanAuto);
  env.run();
  env.hub.reply(kFanLow, false);
  env.run();
  CHECK(!env.fan_we_set_it);
  CHECK_EQ(env.circ_pending_action, 1);

  env.hub.reply(kFanLow);
  env.run();
  CHECK(env.fan_we_set_it);
  CHECK_EQ(env.circ_pending_action, 0);

  env.fan_circ_switch.state = false;
  env.run();
  CHECK_EQ(env.hub.requests.back(), kFanAuto);
  CHECK_EQ(env.circ_pending_action, 2);
  env.hub.reply(kFanLow);
  env.run();
  CHECK(env.fan_we_set_it);
  CHECK_EQ(env.hub.requests.size(), 2);
  env.hub.reply(kFanAuto);
  env.run();
  CHECK(!env.fan_we_set_it);
  CHECK_EQ(env.circ_pending_action, 0);
}

TEST(circulation_yaml_no_frame_or_refusal_leaves_ownership_unchanged) {
  Tick env;
  env.hub.reply(kFanAuto);
  env.hub.queue_writes = false;  // Equality in the optimistic cache.
  env.run();
  CHECK_EQ(env.hub.requests.size(), 1);
  CHECK_EQ(env.circ_pending_action, 0);
  CHECK(!env.fan_we_set_it);

  env.hub.reply(kFanLow);
  env.fan_we_set_it = true;  // A previously confirmed start.
  env.fan_circ_switch.state = false;
  env.hub.accept_writes = false;
  env.run();
  CHECK_EQ(env.hub.requests.back(), kFanAuto);
  CHECK_EQ(env.circ_pending_action, 0);
  CHECK(env.fan_we_set_it);
}

TEST(circulation_yaml_timed_out_stop_retries_without_releasing) {
  Tick env;
  env.hub.reply(kFanLow);
  env.fan_we_set_it = true;
  env.fan_circ_switch.state = false;
  env.run();
  env.clock_ms += 120000;
  env.run();
  CHECK(env.hub.requests == std::vector<uint8_t>({kFanAuto, kFanAuto}));
  CHECK_EQ(env.circ_pending_action, 2);
  CHECK(env.fan_we_set_it);
}

TEST(circulation_yaml_owned_but_wall_serves_auto_clears_and_restarts) {
  Tick env;
  env.hub.reply(kFanAuto);
  env.fan_we_set_it = true;  // Restored from flash, but our LOW is not on the wall.
  env.run();
  CHECK(!env.fan_we_set_it);
  CHECK_EQ(env.circ_ran_min, 0);
  CHECK(env.hub.requests == std::vector<uint8_t>({kFanLow}));
  CHECK_EQ(env.circ_pending_action, 1);
}

TEST(circulation_yaml_ran_minute_counts_only_while_byte_is_low) {
  Tick low;
  low.hub.reply(kFanLow);
  low.fan_we_set_it = true;
  low.run();
  CHECK_EQ(low.circ_ran_min, 1);

  Tick high;
  high.hub.reply(kFanHigh);  // The user raised the fan; the owned flag is stale.
  high.fan_we_set_it = true;
  high.run();
  CHECK_EQ(high.circ_ran_min, 0);
  CHECK(high.fan_we_set_it);  // Still owed; released when the window closes.
}
}  // namespace
