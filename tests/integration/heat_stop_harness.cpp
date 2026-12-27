#include "manual_steering_harness.cpp"

namespace {
TEST(heat_stop_yaml_off_cancels_queued_call_and_blocks_new_calls) {
  Controller env;
  env.hub.mode = kModeHeat;
  env.hub.defer = true;
  env.tick(71.2f);
  CHECK(env.hub.armed);
  env.hub.mode = kModeOff;
  env.tick(71.2f);
  CHECK(!env.hub.armed);
  env.tick(73.0f);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK(env.steering_status.state == "wall mode inactive");
  env.hub.mode = -1;
  env.tick(71.2f);
  CHECK_EQ(env.hub.writes.size(), 1);
  CHECK(env.steering_status.state == "waiting for confirmed mode");
}

TEST(heat_stop_yaml_december_26_heat_keeps_custom_park) {
  Controller env;
  env.hub.mode = kModeHeat;
  env.ion_heat_off_f.state = 67;
  env.tick(71.2f);
  env.tick(71.78f);
  env.tick(72.5f);
  CHECK_EQ(env.hub.writes.size(), 2);
  CHECK(env.hub.writes.back() == std::make_pair(67, 73));
}
}  // namespace
