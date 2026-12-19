#include "framework.h"
#include "infinitesp_core.h"
#include <cmath>
#include <string>
#include <vector>

namespace {
using namespace infinitesp_core;
struct Hub {
  static constexpr uint32_t MANUAL_WRITE_MAX_CACHE_AGE_MS = 90000;
  int heat = 72, cool = 76;
  uint64_t now = 1000000;
  int comp = 0, rpm = 0;
  std::vector<std::pair<int,int>> writes;
  int get_activity_heat_f(int a) const { return a == 4 ? heat : 70; }
  int get_activity_cool_f(int a) const { return a == 4 ? cool : 75; }
  int get_compressor_state() const { return comp; }
  int get_blower_rpm() const { return rpm; }
  uint32_t get_comfort_cache_age_ms() const { return 0; }
  uint64_t monotonic_ms() const { return now; }
  auto steer_sensor_reason(float t, int age, int epoch) { return infinitesp_core::steer_sensor_reason(t, age, epoch); }
  int steer_next_state(int s, float t, float target, float on, float off, int cp, int r, int stored,
                       float mh = 75.0f, float mc = 79.0f) {
    return infinitesp_core::steer_next_state(s, t, target, on, off, cp, r, stored, mh, mc);
  }
  auto steer_pair(int s, float target, float mh = 75.0f, float mc = 79.0f) {
    return infinitesp_core::steer_pair(s, target, mh, mc);
  }
  bool write_activity_pair(int a, int h, int c) {
    CHECK_EQ(a, 4);
    heat = h; cool = c;
    writes.emplace_back(h, c);
    return true;
  }
  bool write_activity_heat(int a, int h) { return write_activity_pair(a, h, cool); }
  bool write_activity_cool(int a, int c) { return write_activity_pair(a, heat, c); }
};
struct Controller {
  struct Number {
    float state = 0;
    void publish_state(float v) { state = v; }
    // No flash in the harness: the preference save the yaml
    // uses (adopt path, reject re-set) is a no-op that reports
    // success.
    struct Pref {
      bool save(float *v) {
        (void) v;
        return true;
      }
    };
    template <typename T> Pref make_entity_preference() { return {}; }
  };
  Number manual_heat_setpoint{72}, manual_cool_setpoint{76};
  Number room_target{72}, nursery_heat_on_f{71.4}, nursery_heat_off_f{71.8}, room1_temp{22};
  Number home_heat_setpoint, home_cool_setpoint, away_heat_setpoint, away_cool_setpoint;
  Number sleep_heat_setpoint, sleep_cool_setpoint, wake_heat_setpoint, wake_cool_setpoint;
  struct Switch { bool state = true; } steering_switch;
  struct Clock { int timestamp = 1800000000; Clock now() const { return *this; } } sntp_time;
  struct Status { std::string state; void publish_state(const std::string &v) { state = v; } } steering_status;
  Hub hub;
  Hub *infinitesp_hub = &hub;
  int steer_sensor_reason = 0, steer_state = kSteerIdle, steer_last_logged_reason = -1;
  // Pair-ownership trackers (build 57), initial values as in
  // thermostat.yaml globals.
  int steer_written_heat = -1, steer_written_cool = -1, steer_prev_state = -1;
  float steer_prev_manual_heat = NAN, steer_prev_manual_cool = NAN;
  int steer_prev_cached_heat = -1, steer_prev_cached_cool = -1;
  uint32_t steer_last_logged_ms = 0;
  uint64_t ble_last_seen_ms = 1000000;
  uint32_t millis() const { return hub.now; }
  template<typename... Args> static void log(Args...) {}
#define id(x) x
#define ESP_LOGD(...) log(__VA_ARGS__)
#define ESP_LOGW(...) log(__VA_ARGS__)
#define ESP_LOGI(...) log(__VA_ARGS__)
  void set_heat(float x) {
#include "manual_heat_setpoint.inc"
  }
  void set_cool(float x) {
#include "manual_cool_setpoint.inc"
  }
#undef ESP_LOGD
#undef ESP_LOGW
#undef ESP_LOGI
  void sync() {
#include "sync.inc"
  }
  void tick(float f) {
    room1_temp.state = (f-32)*5/9;
#define ESP_LOGD(...) log(__VA_ARGS__)
#define ESP_LOGW(...) log(__VA_ARGS__)
#define ESP_LOGI(...) log(__VA_ARGS__)
#include "steering.inc"
#undef ESP_LOGD
#undef ESP_LOGW
#undef ESP_LOGI
  }
#undef id
};
TEST(steering_yaml_manual_values_survive_park_and_readback) {
  Controller env;
  env.set_heat(71);
  env.set_cool(76);
  CHECK(env.hub.writes.empty());
  env.tick(72);
  // Build 58: the parked pair is (H-4, C+4) = (67, 80) with
  // the manual pair (71, 76) set above.
  CHECK(env.hub.writes.back() == std::make_pair(67, 80));
  env.sync();
  CHECK_EQ(env.manual_heat_setpoint.state, 71);
  CHECK_EQ(env.manual_cool_setpoint.state, 76);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
  env.tick(70.3);
  // Build 57: the call pair is the owner's manual pair
  // (71, 76) as set above — not the computed (73, 76).
  CHECK(env.hub.writes.back() == std::make_pair(71, 76));
  env.sync();
  env.tick(71.9);
  CHECK(env.hub.writes.back() == std::make_pair(67, 80));
  env.tick(77);
  // Same manual pair for the cool call.
  CHECK(env.hub.writes.back() == std::make_pair(71, 76));
  CHECK_EQ(env.manual_heat_setpoint.state, 71);
  CHECK_EQ(env.manual_cool_setpoint.state, 76);
}
TEST(steering_yaml_invalid_thresholds_and_stale_sensor_write_nothing) {
  Controller env;
  env.room_target.state = 71.0;  // below heat off 71.8: the triple is invalid
  env.tick(60);
  CHECK(env.hub.writes.empty());
  CHECK(env.steering_status.state == "invalid thresholds");
  env.room_target.state = 72;
  env.hub.now += 901000;
  env.tick(60);
  CHECK(env.hub.writes.empty());
}
}  // namespace
