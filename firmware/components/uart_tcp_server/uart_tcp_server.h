#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/components/async_tcp/async_tcp.h"
#include "byte_ring.h"
#include <memory>
#include <string>

namespace esphome::uart_tcp_server {

static const char *const TAG = "uart_tcp_server";

enum ClientMode : uint8_t {
  CLIENT_MODE_FANOUT = 0,
  CLIENT_MODE_EXCLUSIVE = 1,
};

class UARTTCPServerComponent;

/// One client slot. Every field except server is guarded by the server mutex.
struct ClientState {
  AsyncClient *client{nullptr};  // null = free slot
  // Bytes queued for the client until the TCP send buffer has room.
  ByteRing tx_ring;
  // Last traffic in either direction, for the idle timeout.
  uint32_t last_activity_time{0};
  // Set by the main loop: stop using this client and let the async_tcp task
  // close and delete it.
  bool close_requested{false};
  char peer[24]{};
  UARTTCPServerComponent *server{nullptr};

  bool active() const { return client != nullptr && !close_requested; }
};

class UARTTCPServerComponent : public uart::UARTComponent, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_port(uint16_t port) { port_ = port; }
  void set_max_clients(size_t n) { max_clients_ = n; }
  void set_rx_buffer_size(size_t size) { rx_buffer_size_ = size; }
  void set_tx_buffer_size(size_t size) { tx_buffer_size_ = size; }
  void set_client_mode(ClientMode mode) { client_mode_ = mode; }
  void set_idle_timeout(uint32_t ms) { idle_timeout_ms_ = ms; }
  void set_name(const std::string &name) { name_ = name; }

  // UARTComponent interface
  void write_array(const uint8_t *data, size_t len) override;
  bool peek_byte(uint8_t *data) override;
  bool read_array(uint8_t *data, size_t len) override;
  size_t available() override;
  // Queue room of the slowest client; SIZE_MAX when nobody is connected.
  size_t available_for_write() override;
  uart::UARTFlushResult flush() override;
  // Pure virtual since ESPHome 2026.7.0; a network UART has no hardware
  // settings to load.
  void load_settings(bool dump_config) override {}

 protected:
  void check_logger_conflict() override {}

  // async_tcp task only.
  void accept_client_(AsyncClient *client);
  void release_client_(ClientState *cs, const char *reason);
  void sweep_clients_();
  static void discard_(AsyncClient *client);

  // Main loop only, with the mutex held.
  void drain_tx_(ClientState *cs);
  size_t send_(ClientState *cs, const uint8_t *data, size_t len);

  size_t active_clients_() const;

  uint16_t port_{0};
  size_t max_clients_{2};
  size_t rx_buffer_size_{512};
  size_t tx_buffer_size_{2048};
  ClientMode client_mode_{CLIENT_MODE_FANOUT};
  uint32_t idle_timeout_ms_{0};

  AsyncServer *tcp_server_{nullptr};

  Mutex mutex_;
  // Allocated once in setup(); the array itself never changes afterwards.
  std::unique_ptr<ClientState[]> clients_;
  // Bytes received from all clients, in arrival order.
  ByteRing rx_ring_;
  uint32_t clients_accepted_{0};
  uint32_t clients_rejected_{0};

  std::string name_;

  // Main loop only.
  uint32_t tx_dropped_{0};
  uint32_t tx_dropped_logged_{0};
  uint32_t last_drop_log_ms_{0};
};

}  // namespace esphome::uart_tcp_server
