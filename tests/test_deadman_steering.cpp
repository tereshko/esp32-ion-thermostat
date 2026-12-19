// R3 (owner, 2026-12-15) — dead-man vs nursery steering mutual
// exclusion. Both write the manual pair through the same
// write_activity_pair(): the dead-man writes the parked H-D/C+D pair
// when the HA heartbeat goes stale, the steering law writes its
// own pair every 30 s. The rule, pinned here through the pure
// core decision (infinitesp_core::deadman_may_write): while
// steering is enabled AND its sensor reading is usable, steering
// owns the pair and the dead-man stands down. When steering is
// off, or its sensor is unusable and the law is silent, the
// dead-man may write — a stranded pair is exactly what it exists
// to rescue.
//
// What is NOT here, and why: the dead-man lambda itself lives in
// firmware/thermostat.yaml (ESPHome), so the once-per-outage flag
// behavior — standing down leaves deadman_fired clear, so a
// sensor that goes stale later still gets a rescue — has no host
// test. The decision the lambda consults is pinned here, and the
// last test drives it through the same steer_sensor_reason the
// lambda calls, with the lambda's own inputs.
#include <cmath>
#include <cstdint>
#include <limits>

#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(deadman_steer_off_always_may_write) {
  // Steering off: the dead-man may write whatever the sensor
  // says — there is no law to defer to, and no law to rescue
  // from. Every reason, including kOk (a good reading with the
  // switch off still means the law is silent).
  CHECK(deadman_may_write(false, SteerSensorReason::kOk));
  CHECK(deadman_may_write(false, SteerSensorReason::kOff));
  CHECK(deadman_may_write(false, SteerSensorReason::kNan));
  CHECK(deadman_may_write(false, SteerSensorReason::kClockUnsynced));
  CHECK(deadman_may_write(false, SteerSensorReason::kStale));
  CHECK(deadman_may_write(false, SteerSensorReason::kOutOfRange));
}

TEST(deadman_steer_live_defers) {
  // Steering on with a usable reading: steering owns the pair,
  // the dead-man stands down. This is the conflict itself: a
  // heat call at target 73 parks heat at 74, outside the
  // dead-man's safe band, so without this rule the dead-man
  // would "rescue" the call back to 68 every outage.
  CHECK(!deadman_may_write(true, SteerSensorReason::kOk));
}

TEST(deadman_steer_silent_sensor_may_write) {
  // Steering on but the sensor unusable: the law is silent, so
  // there is nothing to defer to and the dead-man must still
  // rescue a stranded pair. Every non-ok reason, including kOff
  // (the core never returns it — the lambda checks the switch
  // separately — but the decision must not defer on it either).
  CHECK(deadman_may_write(true, SteerSensorReason::kOff));
  CHECK(deadman_may_write(true, SteerSensorReason::kNan));
  CHECK(deadman_may_write(true, SteerSensorReason::kClockUnsynced));
  CHECK(deadman_may_write(true, SteerSensorReason::kStale));
  CHECK(deadman_may_write(true, SteerSensorReason::kOutOfRange));
}

TEST(deadman_steer_reason_agrees_with_sensor_inputs) {
  // The same inputs the dead-man lambda feeds to
  // steer_sensor_reason (room1_temp in C, BLE age in s, SNTP
  // now), driven through the real reason function: only a
  // fresh, plausible reading with steering on defers the
  // dead-man. A reading 1 s past the 900 s staleness edge, a
  // NaN, a 55 C reading (B7 bounds are -10..50 C) and an
  // unsynced clock all leave the dead-man free to write, and
  // steering off leaves it free even with a perfect reading.
  const int now = 1765800000;
  CHECK(!deadman_may_write(true, steer_sensor_reason(21.0f, 100, now)));
  CHECK(deadman_may_write(true, steer_sensor_reason(21.0f, 901, now)));
  // 900 s exactly is still fresh (the staleness test is a strict
  // >), so steering still owns the pair at the edge.
  CHECK(!deadman_may_write(true, steer_sensor_reason(21.0f, 900, now)));
  CHECK(deadman_may_write(true, steer_sensor_reason(std::numeric_limits<float>::quiet_NaN(), 0, now)));
  CHECK(deadman_may_write(true, steer_sensor_reason(55.0f, 0, now)));
  CHECK(deadman_may_write(true, steer_sensor_reason(21.0f, 0, 1699999999)));
  CHECK(deadman_may_write(false, steer_sensor_reason(21.0f, 100, now)));
}

TEST(deadman_outstanding_rescue_survives_sensor_revival) {
  // BUILD 60 (A2, four-agent review): the may_write gate starts
  // a NEW rescue only. A rescue already queued (requested) must
  // be completed even if the sensor revived before the
  // confirmation — the gate used to be re-checked every tick, so
  // the revival abandoned the rescue and no tick ever re-issued
  // the parked write. While the law calls, the law owns the pair
  // and the outstanding rescue waits.
  // New rescue: the old gate, unchanged.
  CHECK(!deadman_rescue_may_write(false, true, SteerSensorReason::kOk, kSteerIdle));
  CHECK(deadman_rescue_may_write(false, true, SteerSensorReason::kStale, kSteerIdle));
  CHECK(deadman_rescue_may_write(false, false, SteerSensorReason::kOk, kSteerIdle));
  // Outstanding rescue, sensor revived, law idle: re-issue.
  CHECK(deadman_rescue_may_write(true, true, SteerSensorReason::kOk, kSteerIdle));
  // Outstanding rescue, sensor revived, law calling: wait.
  CHECK(!deadman_rescue_may_write(true, true, SteerSensorReason::kOk, kSteerHeat));
  CHECK(!deadman_rescue_may_write(true, true, SteerSensorReason::kOk, kSteerCool));
  // Outstanding rescue, steering off: re-issue whatever the sensor says.
  CHECK(deadman_rescue_may_write(true, false, SteerSensorReason::kOk, kSteerHeat));
}
