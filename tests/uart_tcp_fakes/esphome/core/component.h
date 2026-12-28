#pragma once
namespace esphome {
namespace setup_priority { constexpr float AFTER_WIFI = 0; }
struct Component {
  virtual ~Component() = default;
  virtual void setup() = 0;
  virtual void loop() = 0;
  virtual void dump_config() = 0;
  virtual float get_setup_priority() const = 0;
  void mark_failed() { failed = true; }
  bool failed = false;
};
}
