#pragma once

#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

#include "esphome/components/infinitesp/infinitesp.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace units_test {
class Hub : public esphome::infinitesp::InfinitESPComponent {
 public:
  void prepare(esphome::uart::UARTComponent *uart) {
    set_uart_parent(uart);
    const char *configured = std::getenv("THERMOSTAT_TEST_UNITS");
    const std::string_view mode = configured != nullptr ? configured : "auto";
    set_sam_address(mode == "passive" ? 0 : 0x92);
    using esphome::infinitesp::TemperatureUnit;
    if (mode == "fixed-c") set_temperature_unit(TemperatureUnit::CELSIUS);
    else if (mode == "fixed-f") set_temperature_unit(TemperatureUnit::FAHRENHEIT);
    else set_temperature_unit(TemperatureUnit::AUTO);
    set_diag_writes_allowed(true);
    ready_ = true;
    ESP_LOGI("UnitsTest", "READY");
  }

  void tick() {
    if (!ready_)
      return;
    // Silence unrelated autonomous polls. RX, decoding, guarded writes, and
    // queue draining still go through the production component.
    const auto now = esphome::millis();
    last_poll_time_ = last_slow_poll_time_ = last_comfort_poll_ms_ = last_sysctrl_poll_ms_ = now;
    last_odu_slow_poll_time_ = last_discovery_poll_ms_ = last_unit_poll_ms_ = now;
    loop();

    static const char *path = "/tmp/infinitesp-units-command";
    auto *file = std::fopen(path, "r");
    if (file == nullptr)
      return;
    unsigned index = 0, size = 0;
    char action[16]{};
    const int parsed = std::fscanf(file, "%u %15s %u", &index, action, &size);
    std::fclose(file);
    std::remove(path);
    if (parsed < 2)
      return;

    int result = -1;
    const char *reason = nullptr;
    const std::string_view command(action);
    if (command == "comfort") {
      result = write_activity_pair(4, 68, 78);
    } else if (command == "diagnostic" && parsed == 3 && size <= 253) {
      bool unknown = false;
      result = diag_write_request(0x44, 0x0705, std::vector<uint8_t>(size, 0x2A), unknown, &reason);
    }
    ESP_LOGI("UnitsTest", "PROBE %u c=%d known=%d result=%d seq=%u reason=%s", index,
             bus_uses_celsius(), metric_units_known_, result, (unsigned) comfort_write_sequence(),
             reason ? reason : "-");
  }

 private:
  bool ready_ = false;
};

inline Hub &hub() {
  static Hub instance;
  return instance;
}
}  // namespace units_test
