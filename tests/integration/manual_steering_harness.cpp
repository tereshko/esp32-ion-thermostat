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
  int mode = -1;  // wall system mode (-1 unknown: the core fails open)
  struct Wall {
    int heat_f = 72, cool_f = 76;
    int heat(int a) const { return a == 4 ? heat_f : 70; }
    int cool(int a) const { return a == 4 ? cool_f : 75; }
  } wall;
  uint32_t sequence = 0;
  bool defer = false, armed = false, refuse = false;
  std::pair<int, int> verified{-1, -1};
  // Build 61 (path #3): consecutive mismatches of the armed pair.
  int mismatch_count = 0;
  bool comfort_verify_mismatch_stuck() const {
    return armed && mismatch_count >= infinitesp_core::kComfortVerifyMismatchStuckThreshold;
  }
  // Simulate a 400A reply judging the armed write a mismatch:
  // the wall does not serve the queued pair; the repeat keeps
  // the verification armed on the same pair.
  void mismatch() {
    if (armed)
      mismatch_count++;
  }
  const Wall &comfort_readback() const { return wall; }
  uint32_t comfort_write_sequence() const { return sequence; }
  // Build 60 (adopt gates): the steering tick's
  // write_in_flight flag reads whether the hub's 400A
  // verification is still pending. In the stub the
  // verification is pending exactly while a write is armed
  // and not yet confirmed or dropped.
  bool comfort_verify_pending() const { return armed; }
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
  // Schedule profiles (home/away/sleep/wake) — the documented
  // wall values (68/76, 60/80, 68/76, 68/76); a test may move
  // one to model a re-seed source.
  std::pair<int, int> profiles[4] = {{68, 76}, {60, 80}, {68, 76}, {68, 76}};
  int get_activity_heat_f(int a) const {
    return a == 4 ? heat : (a >= 0 && a < 4 ? profiles[a].first : 70);
  }
  int get_activity_cool_f(int a) const {
    return a == 4 ? cool : (a >= 0 && a < 4 ? profiles[a].second : 75);
  }
  int get_compressor_state() const { return comp; }
  int get_blower_rpm() const { return rpm; }
  int get_system_mode() const { return mode; }
  uint32_t get_comfort_cache_age_ms() const { return 0; }
  uint64_t monotonic_ms() const { return now; }
  auto steer_sensor_reason(float t, int age, int epoch) { return infinitesp_core::steer_sensor_reason(t, age, epoch); }
  int steer_next_state(int s, float t, float target, float on, float off, int cp, int r, int stored,
                       float mh = 75.0f, float mc = 79.0f, int stored_cool = 79, int mode = -1,
                       uint32_t row_age_ms = 0, int written_heat = -1, int written_cool = -1,
                       bool write_settled = true) {
    return infinitesp_core::steer_next_state(s, t, target, on, off, cp, r, stored, stored_cool, mh, mc,
                                            mode, row_age_ms, written_heat, written_cool, write_settled);
  }
  auto steer_pair(int s, float target, float mh = 75.0f, float mc = 79.0f) {
    return infinitesp_core::steer_pair(s, target, mh, mc);
  }
  bool write_activity_pair(int a, int h, int c) {
    CHECK_EQ(a, 4);
    if (refuse) return false;
    if (heat == h && cool == c) return true;
    heat = h; cool = c;
    writes.emplace_back(h, c);
    ++sequence;
    verified = {-1, -1};
    mismatch_count = 0;  // Build 61 (path #3): a new arming starts a fresh count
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
  Number room_target{72}, nursery_heat_on_f{71.4}, nursery_heat_off_f{71.8}, room1_temp{22};
  Number home_heat_setpoint, home_cool_setpoint, away_heat_setpoint, away_cool_setpoint;
  Number sleep_heat_setpoint, sleep_cool_setpoint, wake_heat_setpoint, wake_cool_setpoint;
  struct Switch { bool state = true; } steering_switch;
  struct Clock { int timestamp = 1800000000; Clock now() const { return *this; } } sntp_time;
  struct Status { std::string state; void publish_state(const std::string &v) { state = v; } } steering_status;
  Hub hub;
  Hub *infinitesp_hub = &hub;
  int steer_sensor_reason = 0, steer_state = kSteerIdle, steer_last_logged_reason = -1;
  // Build 60 (E1): the manual-number set_action flags a refused
  // direct write so the YAML re-set can restore the kept value.
  bool manual_heat_write_refused = false, manual_cool_write_refused = false;
  // Pair-ownership trackers (build 57), initial values as in
  // thermostat.yaml globals.
  int steer_written_heat = -1, steer_written_cool = -1, steer_prev_state = -1;
  bool steer_write_pending = false;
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
TEST(steering_yaml_manual_write_refusal_keeps_value) {
  // BUILD 60 (E1, four-agent review): with steering OFF the
  // manual number IS the write. A write the hub refuses must not
  // publish the requested value as if it landed: the number keeps
  // (publishes) the old value, queues nothing, and flags the
  // re-set. An accepted write publishes the new value.
  Controller env;
  env.steering_switch.state = false;
  env.set_cool(79);  // cool first: the heat set needs x + 3 <= cool
  CHECK_EQ(env.hub.writes.size(), 1);
  env.hub.refuse = true;
  env.set_heat(76);
  CHECK_EQ(env.manual_heat_setpoint.state, 72);  // kept, not 76
  CHECK_EQ(env.hub.writes.size(), 1);  // nothing queued
  CHECK(env.manual_heat_write_refused);
  env.hub.refuse = false;
  env.set_heat(76);
  CHECK_EQ(env.manual_heat_setpoint.state, 76);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(!env.manual_heat_write_refused);
}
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
TEST(steering_yaml_dropped_call_retries_after_real_poll) {
  // BUILD 60 (block 4.1 — R8, four-agent review): a queued
  // heat CALL the drain dropped must be re-issued, not waited
  // on forever. Build 59 (Codex) closes it in the tick's
  // pending-settle — this test proves the retry for a CALL
  // (Codex's test covers the STOP direction only). It also
  // pins block 3's write_settled gate: on the drop tick the
  // wall still shows the parked pair while the law calls Heat,
  // and without the gate the parked-row rule would kill the
  // call on that byte instead of retrying it.
  // (The cool set must come first: the heat set_action
  // rejects x when x + 3 > the cool number, and cool is
  // still 76 until it is set to 79.)
  Controller env;
  env.set_cool(79);
  env.set_heat(75);
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));
  env.hub.defer = true;
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(env.hub.writes.back() == std::make_pair(75, 79));
  CHECK(env.hub.armed);
  CHECK_EQ(env.hub.wall.heat_f, 71);
  env.tick(70.3);  // verification still armed: the hub owns the retry
  CHECK_EQ(env.hub.writes.size(), 2);
  env.hub.drop();  // the drain dropped the call frame, verification disarmed
  env.tick(70.3);  // optimistic cache still shows the call pair: no new write yet
  CHECK_EQ(env.hub.writes.size(), 2);
  env.hub.poll(71, 83);  // the real poll: the wall still holds the parked pair — the call never landed
  env.tick(70.3);  // the pending-settle invalidated `written`: the call is re-issued
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK(env.hub.writes.back() == std::make_pair(75, 79));
  env.hub.defer = false;
  env.hub.confirm();
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK_EQ(env.hub.wall.heat_f, 75);
}
TEST(steering_yaml_dropped_stop_retries_after_real_poll) {
  Controller env;
  env.tick(70.3);
  CHECK_EQ(env.hub.wall.heat_f, 72);
  env.hub.defer = true;
  env.tick(72);
  CHECK(env.hub.armed);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK_EQ(env.hub.wall.heat_f, 72);
  env.tick(72); // optimistic cache is parked, verification still armed
  CHECK_EQ(env.hub.writes.size(), 1);
  env.hub.drop();
  env.tick(72); // optimistic cache still parked, no new write yet
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK(env.steering_status.state == "write refused");
  env.hub.poll(72, 76);
  env.hub.refuse = true;
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
  env.hub.refuse = false;
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(env.hub.writes.back() == std::make_pair(68, 80));
  env.hub.confirm();
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK_EQ(env.hub.wall.heat_f, 68);
  CHECK_EQ(env.manual_heat_setpoint.state, 72);
}
TEST(steering_yaml_idle_wall_edit_survives_next_ticks_and_next_call) {
  Controller env;
  env.set_cool(79);
  env.set_heat(75);
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));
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
  CHECK(env.hub.writes.back() == std::make_pair(72, 84));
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
  CHECK(env.hub.writes.back() == std::make_pair(67, 80));
  env.hub.poll(72, 76); // the owner returns to the pre-write pair
  env.tick(72);
  CHECK_EQ(env.manual_heat_setpoint.state, 72);
  CHECK_EQ(env.manual_cool_setpoint.state, 76);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 1);
}
TEST(steering_yaml_overshoot_past_cool_on_recalls_heat) {
  // BUILD 61 regression pin for the 03:31 incident (SM4, fixed
  // in build 60): with the wall in Heat, an overshoot past the
  // mirrored cool-on threshold must NOT recall heat. Thresholds
  // 71.5/71.7, target 72, manual (75, 79): cool_on = 72.5.
  Controller env;
  env.set_cool(79);
  env.set_heat(75);
  env.hub.mode = infinitesp_core::kModeHeat;  // wall in Heat
  env.tick(71.4);  // call
  CHECK(env.hub.writes.back() == std::make_pair(75, 79));
  env.tick(71.8);  // stop: park (71, 83)
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));
  env.tick(72.7);  // overshoot past cool_on 72.5 — no recall in Heat
  CHECK_EQ(env.hub.writes.size(), 2);
  env.tick(73.0);
  env.tick(73.5);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK_EQ(env.hub.wall.heat_f, 71);
  CHECK(env.steering_status.state == "ok");
}
TEST(steering_yaml_confirmed_park_then_wall_restores_call_pair) {
  // BUILD 61 (path #2): the park verified on the wall, then the
  // wall re-seeded Manual from its active profile back to the
  // call pair. The law must re-assert the park — three ticks,
  // the park goes back out and sticks.
  Controller env;
  env.set_cool(79);
  env.set_heat(75);
  env.tick(72);  // park (71, 83) written and confirmed
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));
  CHECK_EQ(env.hub.wall.heat_f, 71);
  env.hub.poll(75, 79);  // the wall re-seeds Manual from its profile
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));
  env.tick(72);
  env.tick(72);
  CHECK_EQ(env.hub.wall.heat_f, 71);
}
TEST(steering_yaml_reseed_to_profile_is_not_adopted) {
  // BUILD 61 (re-seed adopt gate, 08:25 evidence): call (75, 79)
  // → stop, park (71, 83) confirmed → the wall re-seeds Manual
  // to the active (home) profile (73, 79) → ticks: the law
  // re-asserts the park and does NOT adopt 73 into the manual
  // numbers. (The wall row is integral — the 73.5 on the live
  // dashboard can only be an HA-side set, not an adopt; the
  // repro uses the integer 73 the wall can actually hold.)
  Controller env;
  env.nursery_heat_on_f.state = 71.5f;
  env.nursery_heat_off_f.state = 71.7f;
  env.set_cool(79);
  env.set_heat(75);
  env.hub.profiles[0] = {73, 79};  // home profile holds 73/79
  env.tick(71.4);  // call (75, 79)
  CHECK(env.hub.writes.back() == std::make_pair(75, 79));
  env.tick(71.8);  // stop: park (71, 83) confirmed
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));
  CHECK_EQ(env.hub.wall.heat_f, 71);
  env.hub.poll(73, 79);  // the wall re-seeds Manual from its home profile
  env.tick(72);
  CHECK(env.hub.writes.back() == std::make_pair(71, 83));  // park re-asserted, not adopted
  CHECK_EQ(env.manual_heat_setpoint.state, 75);
  CHECK_EQ(env.manual_cool_setpoint.state, 79);
  env.tick(72);
  env.tick(72);
  CHECK_EQ(env.hub.writes.size(), 3);
  CHECK_EQ(env.hub.wall.heat_f, 71);
}
TEST(steering_yaml_wall_not_adopting_after_repeated_mismatch) {
  // BUILD 61 (path #3): the wall refuses the same pair three
  // times in a row — the status stops saying "ok" and names the
  // wall. One or two mismatches still read "ok"; adopting the
  // pair clears it.
  Controller env;
  env.set_cool(79);
  env.set_heat(75);
  env.hub.defer = true;
  env.tick(72);  // park (71, 83) queued, verification armed
  CHECK(env.hub.armed);
  CHECK(env.steering_status.state == "ok");
  env.hub.mismatch();  // 1st refusal
  env.tick(72);
  CHECK(env.steering_status.state == "ok");
  env.hub.mismatch();  // 2nd refusal
  env.tick(72);
  CHECK(env.steering_status.state == "ok");
  env.hub.mismatch();  // 3rd refusal — stuck
  env.tick(72);
  CHECK(env.steering_status.state == "wall not adopting");
  env.hub.confirm();  // the wall adopts the park after all
  env.tick(72);
  CHECK(env.steering_status.state == "ok");
}
TEST(steering_yaml_new_call_supersedes_pending_stop) {
  Controller env;
  env.tick(70.3);
  env.hub.defer = true;
  env.tick(72);
  CHECK(env.hub.armed);
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(env.hub.writes.back() == std::make_pair(72, 76));
  env.hub.confirm();
  env.tick(70.3);
  CHECK_EQ(env.hub.writes.size(), 2);
}
}  // namespace
