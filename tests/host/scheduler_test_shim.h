#pragma once

#include "esphome/components/infinitesp/infinitesp.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace scheduler_test {
class Hub : public esphome::infinitesp::InfinitESPComponent {
 public:
  void prepare(esphome::uart::UARTComponent *uart, bool emulate_sam) {
    set_uart_parent(uart);
    set_sam_address(emulate_sam ? 0x92 : 0);
    set_temperature_unit(esphome::infinitesp::TemperatureUnit::AUTO);
    set_odu_address(0x56);
    store_register_(0x56, 0x0304, {0});
    const auto now = esphome::millis();
    bus_online_ = true;
    last_reply_time_ = now;
    last_poll_time_ = now;
    last_comfort_poll_ms_ = now;
    last_sysctrl_poll_ms_ = now;
    // The regular slow poll, ODU, discovery, and diagnostic are due together.
    // The passive case instead makes discovery and the metric poll due together.
    last_slow_poll_time_ = now - 32000;
    last_odu_slow_poll_time_ = now - 32000;
    last_discovery_poll_ms_ = now - 4000;
    last_unit_poll_ms_ = now - 6000;
    last_rx_time_ = now - 100;
    if (!diag_read_request(0x44, 0x0606))
      ESP_LOGE("SchedulerTest", "diagnostic request was refused");

    if (emulate_sam) {
      // Synthetic non-guarded write competing for the same bus slot.
      PendingRetransmit queued{};
      queued.dst = 0x20;
      queued.dst_bus = 1;
      queued.func = 0x0C;
      queued.payload = {0x00, 0x07, 0x05, 0x01};
      queued.fire_ms = now;
      pending_retransmits_.push_back(queued);
    }
  }

  void tick(const char *scenario, unsigned index) {
    // Advance the post-TX idle window without waiting on real poll deadlines.
    // loop() itself still chooses what to transmit.
    last_own_tx_ms_ = esphome::millis() - 201;
    const auto before = diag_tx_seq_;
    loop();
    ESP_LOGI("SchedulerTest", "STEP %s %u TX %u", scenario, index,
             (unsigned) (diag_tx_seq_ - before));
  }
};

inline void run(esphome::uart::UARTComponent *uart) {
  static Hub sam;
  static Hub passive;
  sam.prepare(uart, true);
  for (unsigned i = 0; i < 6; i++)
    sam.tick("sam", i);
  passive.prepare(uart, false);
  for (unsigned i = 0; i < 4; i++)
    passive.tick("passive", i);
  ESP_LOGI("SchedulerTest", "scheduler test complete");
}
}  // namespace scheduler_test
