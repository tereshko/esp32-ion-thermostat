#include "framework.h"
#include "infinitesp_core.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace {
using namespace infinitesp_core;

constexpr uint64_t HOUR_MS = 3600000;
constexpr uint64_t START_MS = 100;
constexpr int32_t WALL_EPOCH = 1800000000;

struct Hub {
  ComfortReadback wall;
  uint64_t clock_ms = START_MS;
  uint32_t sequence = 0;
  bool accept = true;
  bool queue = true;
  bool armed = false;
  int expected_heat = 71, expected_cool = 83;
  std::vector<std::pair<uint8_t, uint8_t>> requests;

  uint64_t monotonic_ms() const { return clock_ms; }
  uint32_t comfort_write_sequence() const { return sequence; }
  const ComfortReadback &comfort_readback() const { return wall; }
  bool comfort_verify_armed_for(uint8_t activity, uint8_t heat, uint8_t cool) const {
    CHECK_EQ(activity, 4);
    CHECK_EQ(heat, expected_heat);
    CHECK_EQ(cool, expected_cool);
    return armed;
  }

  bool write_activity_pair(uint8_t activity, uint8_t heat, uint8_t cool) {
    CHECK_EQ(activity, 4);
    requests.emplace_back(heat, cool);
    if (accept && queue) {
      sequence++;
      armed = true;
    }
    return accept;
  }

  auto steer_sensor_reason(float celsius, int age, int epoch) const {
    return infinitesp_core::steer_sensor_reason(celsius, age, epoch);
  }

  void reply(uint8_t heat = 73, uint8_t cool = 80, bool valid = true) {
    std::vector<uint8_t> row;
    for (size_t i = 0; i < kComfortRowSize / kComfortEntrySize; i++)
      row.insert(row.end(), {heat, cool, 0, 0, 0, 0, 0});
    if (!valid)
      row.pop_back();
    wall.observe(row);
  }
};

struct Controller {
  struct Number {
    float state;
    void publish_state(float value) { state = value; }
  };
  struct Switch { bool state; };
  struct WallClock {
    int32_t timestamp = WALL_EPOCH;
    WallClock now() const { return *this; }
  } sntp_time;

  Hub hub;
  Hub *infinitesp_hub = &hub;
  Number ha_heartbeat{0}, deadman_hours{1}, room1_temp{21};
  Number room_target{72};
  // Build 57: the dead-man lambda reads the manual numbers for
  // the parked pair and invalidates the steering law's
  // written-pair tracker when it moves the wall pair. The
  // harness must declare the same ids the production lambda
  // uses, as the manual-steering harness does for the tick.
  Number manual_heat_setpoint{75}, manual_cool_setpoint{79};
  int steer_written_heat = -1, steer_written_cool = -1;
  // Build 60 (A2): the dead-man lambda reads the law state to
  // decide whether an outstanding rescue may be re-issued.
  int steer_state = kSteerIdle;
  Switch deadman_switch{true}, steering_switch{false};
  bool automations_enabled = true;
  bool deadman_requested = false;
  bool deadman_fired = false;
  uint64_t ha_heartbeat_received_ms = UINT64_MAX;
  uint64_t ble_last_seen_ms = UINT64_MAX;
  uint32_t deadman_request_reply = 0;

#define id(x) x
  void receive(float x) {
#include "heartbeat.inc"
  }

  template<typename... Args>
  static void ignore_log(Args...) {}

  void tick() {
#define ESP_LOGW(...) ignore_log(__VA_ARGS__)
#include "deadman.inc"
#undef ESP_LOGW
  }
#undef id

  void expire_with_unsafe_pair() {
    receive(WALL_EPOCH);
    hub.clock_ms += HOUR_MS;
    hub.reply();
  }
};

TEST(deadman_yaml_no_heartbeat_or_explicit_disarm_never_writes) {
  Controller env;
  env.hub.clock_ms += 4 * HOUR_MS;
  env.hub.reply();
  env.tick();
  CHECK(env.hub.requests.empty());

  env.receive(WALL_EPOCH);
  env.receive(0);
  CHECK_EQ(env.ha_heartbeat_received_ms, UINT64_MAX);
  env.hub.clock_ms += 4 * HOUR_MS;
  env.tick();
  CHECK(env.hub.requests.empty());
}

TEST(deadman_yaml_deadline_uses_receipt_time_after_wall_clock_steps_back) {
  Controller env;
  env.receive(WALL_EPOCH);
  env.hub.reply();
  env.sntp_time.timestamp -= 7200;
  env.hub.clock_ms += HOUR_MS - 1;
  env.tick();
  CHECK(env.hub.requests.empty());
  env.hub.clock_ms++;
  env.tick();
  const std::vector<std::pair<uint8_t, uint8_t>> baseline{{71, 83}};
  CHECK(env.hub.requests == baseline);
  CHECK(env.deadman_requested);
  CHECK(!env.deadman_fired);
}

TEST(deadman_yaml_refusal_then_confirmation_is_once_per_outage) {
  Controller env;
  env.expire_with_unsafe_pair();
  env.hub.accept = false;
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 1);
  CHECK(!env.deadman_requested && !env.deadman_fired);

  env.hub.accept = true;
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
  CHECK(env.deadman_requested);
  env.hub.reply(71, 83, false);
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
  CHECK(!env.deadman_fired);

  env.hub.reply(71, 83);
  env.tick();
  CHECK(env.deadman_fired && !env.deadman_requested);
  env.hub.armed = false;
  env.hub.reply();
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
}

TEST(deadman_yaml_disarmed_write_retries_but_in_flight_write_waits) {
  Controller env;
  env.expire_with_unsafe_pair();
  env.tick();
  env.hub.reply();  // A non-matching reply, while the hub still has a retry armed.
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 1);
  CHECK(env.deadman_requested && !env.deadman_fired);

  env.hub.armed = false;  // Retry budget expired or TX guard dropped the write.
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
  CHECK(env.deadman_requested && !env.deadman_fired);
}

TEST(deadman_yaml_no_op_does_not_create_a_pending_verification) {
  Controller env;
  env.expire_with_unsafe_pair();
  env.hub.queue = false;  // Cached bytes already match, no new write frame.
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 1);
  CHECK(!env.deadman_requested && !env.deadman_fired);
  env.hub.reply(71, 83);
  env.tick();
  CHECK(!env.deadman_fired);
}

TEST(deadman_yaml_new_heartbeat_rearms_after_a_settled_outage) {
  Controller env;
  env.expire_with_unsafe_pair();
  env.tick();
  env.hub.reply(71, 83);
  env.tick();
  CHECK(env.deadman_fired);

  env.hub.armed = false;
  env.receive(static_cast<float>(WALL_EPOCH - 7200));
  CHECK(!env.deadman_fired && !env.deadman_requested);
  env.hub.reply();
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 1);
  env.hub.clock_ms += HOUR_MS;
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
}

TEST(deadman_yaml_fresh_steering_stands_down_but_stale_steering_releases) {
  Controller env;
  env.expire_with_unsafe_pair();
  env.steering_switch.state = true;
  env.ble_last_seen_ms = env.hub.clock_ms;
  env.tick();
  CHECK(env.hub.requests.empty());
  CHECK(!env.deadman_fired);

  env.hub.clock_ms += 3600000;  // No BLE updates, same HA outage.
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 1);
}

TEST(deadman_yaml_disabled_or_safe_or_unknown_wall_leaves_setpoints_alone) {
  Controller env;
  env.receive(WALL_EPOCH);
  env.hub.clock_ms += HOUR_MS;
  env.tick();  // Empty wall cache
  CHECK(env.hub.requests.empty());
  // Build 58: the wall pair the dead-man leaves alone is the
  // parked pair (H-4, C+4) = (71, 83) from the manual numbers
  // (75/79) — (68, 76) was the build 57 parked pair from the
  // target and is no longer parked, so the dead-man would
  // (correctly) rewrite it.
  for (auto pair : {std::pair{uint8_t{71}, uint8_t{83}}}) {
    env.hub.reply(pair.first, pair.second);
    env.tick();
    CHECK(env.hub.requests.empty());
  }
  env.hub.reply();
  env.deadman_switch.state = false;
  env.tick();
  CHECK(env.hub.requests.empty());
  env.deadman_switch.state = true;
  env.automations_enabled = false;
  env.tick();
  CHECK(env.hub.requests.empty());
}

TEST(deadman_yaml_disabling_clears_pending_ownership) {
  Controller env;
  env.expire_with_unsafe_pair();
  env.tick();
  CHECK(env.deadman_requested);
  env.automations_enabled = false;
  env.tick();
  CHECK(!env.deadman_requested && !env.deadman_fired);
  env.hub.reply(71, 83);
  env.automations_enabled = true;
  env.tick();
  CHECK(!env.deadman_fired);
}
TEST(deadman_yaml_outstanding_rescue_survives_sensor_revival) {
  // BUILD 60 (A2, four-agent review): a rescue already queued
  // (requested, not confirmed, not in flight) must be re-issued
  // even if the sensor revived meanwhile — the may_write gate
  // starts a NEW rescue only. While the law calls, the rescue
  // waits for the law to own the pair.
  Controller env;
  env.expire_with_unsafe_pair();
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 1);
  CHECK(env.deadman_requested && !env.deadman_fired);
  // The sensor revives (fresh BLE, steering on) and the law is
  // idle: the outstanding rescue is re-issued, not abandoned.
  env.steering_switch.state = true;
  env.ble_last_seen_ms = env.hub.clock_ms;
  env.hub.armed = false;  // retry budget expired / TX guard dropped the write
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
  CHECK(env.deadman_requested && !env.deadman_fired);
  // While the law calls, the outstanding rescue waits.
  env.hub.armed = false;
  env.steer_state = kSteerHeat;
  env.tick();
  CHECK_EQ(env.hub.requests.size(), 2);
  CHECK(env.deadman_requested && !env.deadman_fired);
}
TEST(deadman_yaml_park_uses_manual_pair) {
  // Was deadman_yaml_park_uses_target: the parked pair used
  // to be (target-4, target+4). Build 58: it is (H-4, C+4) =
  // (71, 83) from the manual numbers (75/79) — the target
  // plays no part, so at target 70 the park is still (71, 83).
  Controller env;
  env.room_target.state = 70;
  env.hub.expected_heat = 71;
  env.hub.expected_cool = 83;
  env.expire_with_unsafe_pair();
  env.tick();
  const std::vector<std::pair<uint8_t, uint8_t>> baseline{{71, 83}};
  CHECK(env.hub.requests == baseline);
  CHECK(!env.deadman_fired);
  env.hub.reply(71, 83);
  env.tick();
  CHECK(env.deadman_fired);
}

}  // namespace
