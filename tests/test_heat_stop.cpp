#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(heat_stop_mode_gate_fails_closed) {
  for (int mode : {-1, kModeOff + 0, kModeFanOnly + 0, 255}) {
    CHECK_EQ(steer_state_for_mode(kSteerHeat, mode), kSteerIdle);
    CHECK_EQ(steer_state_for_mode(kSteerCool, mode), kSteerIdle);
  }
  CHECK_EQ(steering_mode(kModeHeat, 120000, false), kModeHeat);
  CHECK_EQ(steering_mode(kModeHeat, 120001, false), -1);
  CHECK_EQ(steering_mode(kModeHeat, 1, true), -1);
  CHECK_EQ(steering_mode(kModeAuto, UINT32_MAX, false), -1);
  const int call = steer_next_state(kSteerIdle, 72.5f, 72, 71.5f, 71.7f, 0, 0, 67);
  CHECK_EQ(call, kSteerCool);
  auto park = steer_configured_pair(steer_state_for_mode(call, kModeHeat), 72, 76, 67, 73, 81);
  CHECK_EQ(park.first, 67);
  CHECK_EQ(park.second, 73);
}

TEST(heat_stop_ack_is_not_burner_feedback) {
  HeatStopMonitor m;
  m.begin(1000);
  CHECK(std::string(m.update(1100, true, 0, false)) == "Waiting for burner feedback");
  CHECK(std::string(m.update(22000, false, 1, true)) == "Park confirmed, burner still on");
  m.begin(45000);
  m.update(60999, false, 1, true);
  CHECK(!m.warning);
  m.update(61000, false, 1, true);
  CHECK(m.warning);
  CHECK(std::string(m.update(68000, false, 0, true)) == "Park confirmed, burner off");
  CHECK(!m.warning);
}

TEST(heat_stop_needs_actual_ack_even_if_burner_stops_first) {
  HeatStopMonitor m;
  m.begin(500);
  m.update(2000, false, 0, true);
  m.update(60500, false, -1, false);
  CHECK(m.warning);
  m.update(61000, true, -1, false);
  CHECK(!m.warning);
  m.begin(62000);
  m.update(122000, true, -1, true);
  CHECK(m.warning);
}
