#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "alloc_failure.h"

namespace esphome::heap_watch {

/// Heap that operator new and malloc can really use, plus a record of the
/// last failed allocation. ESPHome's debug sensors also count leftover
/// IRAM, which cannot hold ordinary data, so they read about 20 KB high.
class HeapWatch : public PollingComponent {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

  void set_free_sensor(sensor::Sensor *s) { free_sensor_ = s; }
  void set_minimum_sensor(sensor::Sensor *s) { minimum_sensor_ = s; }
  void set_largest_block_sensor(sensor::Sensor *s) { largest_block_sensor_ = s; }
  void set_failed_allocation_sensor(text_sensor::TextSensor *s) { failed_allocation_sensor_ = s; }

  /// Log the heap at a moment of interest, e.g. a BLE scan restart.
  void snapshot(const char *event);

 protected:
  void publish_failure_(const AllocFailure &failure, const char *when);

  sensor::Sensor *free_sensor_{nullptr};
  sensor::Sensor *minimum_sensor_{nullptr};
  sensor::Sensor *largest_block_sensor_{nullptr};
  text_sensor::TextSensor *failed_allocation_sensor_{nullptr};
  AllocFailure previous_boot_{};
  uint32_t reported_failures_{0};
};

}  // namespace esphome::heap_watch
