#pragma once

#include "esphome/components/infinitesp/infinitesp.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace round3_test {
class PinnedEntity : public esphome::infinitesp::InfinitESPEntity {
 public:
  void on_register_update(uint8_t device, uint16_t key) override {
    if (device == 0 && key == 0) bus_events++;
    else updates++;
  }
  unsigned bus_events = 0;
  unsigned updates = 0;
};

class Hub : public esphome::infinitesp::InfinitESPComponent {
 public:
  void prepare(esphome::uart::UARTComponent *uart) {
    set_uart_parent(uart);
    set_sam_address(0x92);
    set_temperature_unit(esphome::infinitesp::TemperatureUnit::FAHRENHEIT);
    set_diag_writes_allowed(true);
    quiet();
  }

  void quiet() {
    const auto now = esphome::millis();
    last_poll_time_ = last_slow_poll_time_ = last_comfort_poll_ms_ = last_sysctrl_poll_ms_ = now;
    last_odu_slow_poll_time_ = last_discovery_poll_ms_ = last_unit_poll_ms_ = now;
    last_own_tx_ms_ = now - 1000;
    last_rx_time_ = now - 1000;
  }

  void expect(const char *label, bool ok) {
    ESP_LOGI("Round3Test", "%s %s", ok ? "PASS" : "FAIL", label);
  }

  void read(uint16_t reg, uint32_t wire_sequence = 0) {
    pending_polls_.push_back({wire_sequence, esphome::millis(), 0x20, reg});
  }

  void receive(uint8_t func, const std::vector<uint8_t> &payload, uint8_t dst = 0x92) {
    for (auto byte : infinitesp_core::build_frame(dst, 1, 0x20, 1, func, payload))
      parse_byte_(byte);
  }

  void comfort(uint8_t fan, uint8_t dst = 0x92) {
    std::vector<uint8_t> row{0, 0x40, 0x0A};
    for (int i = 0; i < 5; ++i)
      row.insert(row.end(), {70, 76, fan, 0, 0, 0, 0});
    receive(0x06, row, dst);
  }

  void test_polls() {
    receive(0x06, {0, 0x40, 0x0A});
    receive(0x15, {4});
    expect("unmatched replies and refusals do not raise received count", diag_reply_received_ == 0);
    read(0x3B02);
    read(0x400A);
    receive(0x15, {4});
    expect("ambiguous refusal leaves both polls outstanding",
           pending_polls_.size() == 2 && diag_reply_received_ == 0 && !poll_target_dropped_(0x20, 0x400A));
    receive(0x06, {0, 0x3B, 0x02});
    expect("matching reply counted once", pending_polls_.size() == 1 && diag_reply_received_ == 1);
    receive(0x15, {0x0A});
    expect("bare row-empty refusal does not drop comfort row",
           pending_polls_.empty() && diag_reply_received_ == 2 && !poll_target_dropped_(0x20, 0x400A));
  }

  void test_diagnostics() {
    const char *reason = nullptr;
    bool unknown = false;
    expect("diagnostic read accepted", diag_read_request(0x44, 0x0606));
    expect("scan and write cannot interrupt mailbox read",
           !diag_scan_start(0x44) && !diag_write_request(0x44, 0x0705, {1}, unknown, &reason));
    quiet();
    loop();
    expect("read starts on idle bus", diag_read_.phase == DiagReadState::SENT);
    diag_read_.deadline_ms = esphome::millis() - 1;
    last_own_tx_ms_ = esphome::millis();
    const auto before = diag_tx_seq_;
    loop();
    expect("read timeout progresses while bus is busy",
           diag_read_.ready && diag_read_.phase == DiagReadState::IDLE && diag_tx_seq_ == before);
    diag_read_result();
    expect("diagnostic write accepted after timeout", diag_write_request(0x44, 0x0705, {1}, unknown, &reason));
    expect("read and scan cannot interrupt queued diagnostic write",
           !diag_read_request(0x44, 0x0606) && !diag_scan_start(0x44));
  }

  void test_pinned() {
    PinnedEntity entity;
    entity.set_device_address(0x44);
    register_entity(&entity);
    notify_entities_(0x45, 0x0306);
    notify_entities_(0x44, 0x0306);
    notify_entities_(0, 0);
    notify_entities_(0, 0);
    expect("pinned entity sees offline and recovery but no other node data",
           entity.bus_events == 2 && entity.updates == 1);
    entities_.clear();
  }

  void test_queued_comfort() {
    comfort(0);
    expect("fan write queues", write_activity_fan(4, 1));
    const auto ticket = comfort_readback().generation();
    read(0x400A);
    comfort(1);
    expect("reply before actual send cannot settle fan",
           comfort_readback().fan(4) == 1 && !comfort_readback().fan_since(ticket, 4, 1));
  }

  void test_sent_comfort() {
    comfort(0);
    expect("write for verification queues", write_activity_fan(4, 1));
    const auto ticket = comfort_readback().generation();
    quiet();
    loop();
    expect("queued comfort actually transmitted", comfort_verify_sent_);
    comfort(1, 0x80);
    expect("snooped matching bytes do not settle", !comfort_readback().fan_since(ticket, 4, 1));
    read(0x400A, comfort_verify_tx_seq_ + 1);
    comfort(1);
    expect("matching post-send poll settles", comfort_readback().fan_since(ticket, 4, 1));
    comfort(0, 0x80);
    expect("current AUTO invalidates earlier LOW evidence", !comfort_readback().fan_since(ticket, 4, 1));
  }
  void test_manual_pair() {
    int state = infinitesp_core::kSteerIdle;
    comfort(0);
    auto step = [&](float sensor, int expected_heat, int expected_cool) {
      state = steer_next_state(state, sensor, 72, 70.4f, 70.8f, 0, 0,
                               get_activity_heat_f(4), get_activity_cool_f(4), 75.0f, 79.0f, -1, 0, -1, -1, true);
      auto pair = steer_pair(state, 72, 75.0f, 79.0f);
      const bool expected = pair.first == expected_heat && pair.second == expected_cool;
      last_comfort_write_ms_ = 0;  // Simulate the elapsed global cooldown.
      bool queued = write_activity_pair(4, pair.first, pair.second);
      const auto ticket = comfort_readback().generation();
      quiet();
      loop();
      const bool sent = comfort_verify_sent_;
      std::vector<uint8_t> row{0, 0x40, 0x0A};
      for (int i = 0; i < 5; ++i)
        row.insert(row.end(), {70, 76, 0, 0, 0, 0, 0});
      row[31] = expected_heat;
      row[32] = expected_cool;
      read(0x400A, comfort_verify_tx_seq_ + 1);
      receive(0x06, row);
      expect("manual steering pair sent and verified", expected && queued && sent &&
             comfort_readback().pair_since(ticket, 4, expected_heat, expected_cool));
    };
    step(72.0f, 71, 83);
    step(70.4f, 75, 79);
    step(70.8f, 71, 83);
  }
};

inline void run(esphome::uart::UARTComponent *uart) {
  esphome::delay(5);
  Hub workbench;
  workbench.prepare(uart);
  workbench.test_polls();
  workbench.test_diagnostics();
  workbench.test_pinned();
  Hub queued;
  queued.prepare(uart);
  queued.test_queued_comfort();
  Hub sent;
  sent.prepare(uart);
  sent.test_sent_comfort();
  Hub manual;
  manual.prepare(uart);
  manual.test_manual_pair();
  ESP_LOGI("Round3Test", "round 3 complete");
}
}  // namespace round3_test
