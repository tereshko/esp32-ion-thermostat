#include "framework.h"
#include "infinitesp_core.h"

using namespace infinitesp_core;

TEST(guarded_row_revision_tracks_changed_wall_bytes_not_identical_polls) {
  WriteRowBase base;
  std::vector<uint8_t> row(kComfortRowSize);
  base.observe(row);
  const auto queued = base.revision;
  base.observe(row);
  CHECK_EQ(base.revision, queued);
  ++row[29];
  base.observe(row);
  CHECK(base.revision != queued);
  CHECK_EQ(base.row[29], 1);
  const auto next_write = base.revision;
  row.pop_back();
  base.observe(row);
  CHECK(base.revision != next_write);
}

TEST(write_confirmation_requires_poll_sent_after_write_even_across_wrap) {
  CHECK(!poll_after_write(12, 13));
  CHECK(!poll_after_write(13, 13));
  CHECK(poll_after_write(14, 13));
  CHECK(poll_after_write(0, UINT32_MAX));
  CHECK(!poll_after_write(UINT32_MAX, 0));
}

TEST(ble_age_uses_elapsed_time_and_refuses_missing_and_future_samples) {
  const uint64_t received = UINT64_C(0xFFFFFF00);
  CHECK_EQ(ble_sample_age_seconds(received + 900000, received), 900);
  CHECK_EQ(ble_sample_age_seconds(received + 901000, received), 901);
  CHECK_EQ(ble_sample_age_seconds(received, UINT64_MAX), INT32_MAX);
  CHECK_EQ(ble_sample_age_seconds(received - 1, received), INT32_MAX);
  CHECK_EQ(steer_sensor_reason(21, -300, 1750000000), SteerSensorReason::kStale);
  CHECK_EQ(steer_sensor_reason(21, ble_sample_age_seconds(received + 901000, received),
                               1750000000), SteerSensorReason::kStale);
}

TEST(burner_readback_clears_stale_on_and_recovers_after_missing_data) {
  struct Sensor {
    bool known = false, value = false;
    int invalidations = 0;
    bool has_state() const { return known; }
    void publish_state(bool next) { known = true; value = next; }
    void invalidate_state() { known = false; ++invalidations; }
  } sensor;
  publish_burner_readback(sensor, -1);
  CHECK_EQ(sensor.invalidations, 0);
  publish_burner_readback(sensor, 1);
  CHECK(sensor.known && sensor.value);
  publish_burner_readback(sensor, -1);
  CHECK(!sensor.known);
  publish_burner_readback(sensor, -1);
  CHECK_EQ(sensor.invalidations, 1);
  publish_burner_readback(sensor, 0);
  CHECK(sensor.known && !sensor.value);
}
