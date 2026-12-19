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
  struct Wall {
    int heat_f = 72, cool_f = 76;
    int heat(int a) const { return a == 4 ? heat_f : 70; }
    int cool(int a) const { return a == 4 ? cool_f : 75; }
  } wall;
  uint32_t sequence = 0;
  bool defer = false, armed = false, refuse = false;
  std::pair<int, int> verified{-1, -1};
  const Wall &comfort_readback() const { return wall; }
  uint32_t comfort_write_sequence() const { return sequence; }
  bool comfort_verify_armed_for(int a, int h, int c) const {
    return a == 4 && armed && heat == h && cool == c;
  }
  bool comfort_pair_verified(int a, int h, int c) const {
    return a == 4 && verified == std::make_pair(h, c);
  }
  void confirm() {
    wall.heat_f = heat;
    wall.cool_f = cool;
    verified = {heat, cool};
    armed = false;
  }
  void drop() { armed = false; }
  void poll(int h, int c) {
    wall.heat_f = heat = h;
    wall.cool_f = cool = c;
  }
  std::vector<std::pair<int,int>> writes;
  int get_activity_heat_f(int a) const { return a == 4 ? heat : 70; }
  int get_activity_cool_f(int a) const { return a == 4 ? cool : 75; }
  int get_compressor_state() const { return comp; }
  int get_blower_rpm() const { return rpm; }
  uint32_t get_comfort_cache_age_ms() const { return 0; }
  uint64_t monotonic_ms() const { return now; }
  auto steer_sensor_reason(float t, int age, int epoch) { return infinitesp_core::steer_sensor_reason(t, age, epoch); }
  int steer_next_state(int s, float t, float target, float on, float off, int cp, int r, int stored) {
    return infinitesp_core::steer_next_state(s, t, target, on, off, cp, r, stored);
  }
  auto steer_pair(int s, float target) { return infinitesp_core::steer_pair(s, target); }
  bool write_activity_pair(int a, int h, int c) {
    CHECK_EQ(a, 4);
    if (refuse) return false;
    if (heat == h && cool == c) return true;
    heat = h; cool = c;
    writes.emplace_back(h, c);
    ++sequence;
    verified = {-1, -1};
    armed = true;
    if (!defer) confirm();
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
  Number room_target{72}, room_heat_on_f{71.4}, room_heat_off_f{71.6}, room1_temp{22};
  Number ion_heat_on_f{76}, ion_heat_off_f{68};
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
  bool steer_write_pending = false;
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
  // Target 72 parks at 68/76 independently of the manual inputs.
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.sync();
  CHECK_EQ(env.manual_heat_setpoint.state, 71);
  CHECK_EQ(env.manual_cool_setpoint.state, 76);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
  env.tick(70.3);
  // Heat call uses the separate Ion setting, not manual H/C.
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  env.sync();
  env.tick(71.9);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.tick(77);
  // The cool call uses the separate classic pair.
  CHECK(env.hub.writes.back() == std::make_pair(68, 71));
  CHECK_EQ(env.manual_heat_setpoint.state, 71);
  CHECK_EQ(env.manual_cool_setpoint.state, 76);
}
TEST(steering_yaml_invalid_thresholds_and_stale_sensor_write_nothing) {
  Controller env;
  env.room_heat_on_f.state = 71.8;  // above off: invalid hysteresis
  env.tick(60);
  CHECK(env.hub.writes.empty());
  CHECK(env.steering_status.state == "invalid thresholds");
  env.room_heat_on_f.state = 71.4;
  env.hub.now += 901000;
  env.tick(60);
  CHECK(env.hub.writes.empty());
}
TEST(steering_yaml_dropped_stop_retries_after_real_poll) {
  Controller env;
  env.tick(70.3);
  CHECK_EQ(env.hub.wall.heat_f, 76);
  env.hub.defer = true;
  env.tick(72);
  CHECK(env.hub.armed);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK_EQ(env.hub.wall.heat_f, 76);
  env.tick(72); // optimistic cache is parked, verification still armed
  CHECK_EQ(env.hub.writes.size(), 2);
  env.hub.drop();
  env.tick(72); // optimistic cache still parked, no new write yet
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(env.steering_status.state == "write refused");
  env.hub.poll(76, 79);
  env.hub.refuse = true;
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 2);
  env.hub.refuse = false;
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.hub.confirm();
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK_EQ(env.hub.wall.heat_f, 68);
  CHECK_EQ(env.manual_heat_setpoint.state, 72);
}
TEST(steering_yaml_idle_wall_edit_survives_next_ticks_and_next_call) {
  Controller env;
  env.set_cool(79);
  env.set_heat(75);
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.tick(72);
  env.hub.poll(76, 80);
  env.tick(72);
  CHECK_EQ(env.manual_heat_setpoint.state, 76);
  CHECK_EQ(env.manual_cool_setpoint.state, 80);
  env.tick(72);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK_EQ(env.hub.wall.heat_f, 76);
  env.tick(70.3);
  CHECK_EQ(env.hub.wall.heat_f, 76);
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
}
TEST(steering_yaml_wall_edit_after_verified_write_is_adopted) {
  Controller env;
  env.tick(72);
  env.hub.poll(74, 78); // write verified, wall subsequently edited before next tick
  env.tick(72);
  CHECK_EQ(env.manual_heat_setpoint.state, 74);
  CHECK_EQ(env.manual_cool_setpoint.state, 78);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
}
TEST(steering_yaml_confirmed_park_then_wall_restores_previous_pair) {
  Controller env;
  env.set_heat(71);
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.hub.poll(72, 76); // the owner returns to the pre-write pair
  env.tick(72);
  CHECK_EQ(env.manual_heat_setpoint.state, 72);
  CHECK_EQ(env.manual_cool_setpoint.state, 76);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
}
TEST(steering_yaml_new_call_supersedes_pending_stop) {
  Controller env;
  env.tick(70.3);
  env.hub.defer = true;
  env.tick(72);
  CHECK(env.hub.armed);
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  env.hub.confirm();
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 3);
}
TEST(steering_yaml_target_change_keeps_absolute_room_thresholds) {
  Controller env;
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.room_target.state = 73;
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(68, 77));
  env.tick(71.3);
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  env.tick(71.7);
  CHECK(env.hub.writes.back() == std::make_pair(68, 77));
}
TEST(steering_yaml_manual_setpoint_edit_does_not_change_active_classic_call) {
  Controller env;
  env.tick(70.3);
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  env.set_cool(79);
  env.set_heat(75);
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK_EQ(env.manual_heat_setpoint.state, 75);
  CHECK_EQ(env.manual_cool_setpoint.state, 79);
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
}
TEST(steering_yaml_ion_settings_change_active_pair_and_stop_pair) {
  Controller env;
  env.tick(71.4f);
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  CHECK(env.hub.wall.heat_f > 74);
  env.ion_heat_on_f.state = 78;
  env.tick(71.5f);
  CHECK(env.hub.writes.back() == std::make_pair(78, 81));
  env.ion_heat_off_f.state = 66;
  env.tick(71.6f);
  CHECK(env.hub.writes.back() == std::make_pair(66, 76));
  CHECK(env.hub.wall.heat_f < 74);
}
TEST(steering_yaml_dropped_start_retries_until_confirmed) {
  Controller env;
  env.tick(72);
  env.hub.defer = true;
  env.hub.refuse = true;
  env.tick(71.3f);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK(env.steering_status.state == "write refused");
  env.hub.refuse = false;
  env.tick(71.3f);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  env.tick(71.3f);
  CHECK_EQ(env.hub.writes.size(), 2);
  env.hub.drop();
  env.hub.poll(68, 76);
  env.tick(71.3f);
  CHECK_EQ(env.hub.writes.size(), 3);
  env.hub.confirm();
  env.tick(71.3f);
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK_EQ(env.hub.wall.heat_f, 76);
}
TEST(steering_yaml_invalid_ion_settings_write_nothing) {
  Controller env;
  env.ion_heat_on_f.state = 67;
  env.tick(71.3f);
  CHECK(env.hub.writes.empty());
  CHECK(env.steering_status.state == "invalid Ion heat settings");
}
TEST(steering_yaml_refused_stop_does_not_re_adopt_blower_inside_band) {
  Controller env;
  env.tick(71.3f);
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
  env.hub.rpm = 800;
  env.hub.refuse = true;
  env.tick(71.6f);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK_EQ(env.steer_state, kSteerIdle);
  env.hub.refuse = false;
  env.tick(71.5f); // old call still runs, but the room did not cross the on threshold
  CHECK_EQ(env.steer_state, kSteerIdle);
  CHECK(env.hub.writes.back() == std::make_pair(68, 76));
  env.tick(71.5f);
  CHECK_EQ(env.hub.writes.size(), 2);
  env.tick(71.3f); // a genuinely cold room can always start a new call
  CHECK(env.hub.writes.back() == std::make_pair(76, 79));
}
}  // namespace
