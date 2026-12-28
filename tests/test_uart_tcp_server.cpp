#include "framework.h"
#include "esphome/core/hal.h"
#include "../firmware/components/uart_tcp_server/uart_tcp_server.h"

namespace {
struct Server : esphome::uart_tcp_server::UARTTCPServerComponent {
  ~Server() override { delete tcp_server_; }
  AsyncClient *connect() {
    auto *client = new AsyncClient;
    accept_client_(client);
    return client;
  }
  unsigned dropped() const { return tx_dropped_; }
};
}

TEST(node_tcp_reconnects_release_client_and_buffer) {
  Server server;
  server.setup();
  const int closed = AsyncClient::closed;
  for (int i = 0; i < 500; ++i) {
    auto *client = server.connect();
    CHECK_EQ(live_buffers, 2);
    client->finish();
    CHECK_EQ(AsyncClient::live, 0);
    CHECK_EQ(live_buffers, 1);
  }
  CHECK_EQ(AsyncClient::closed - closed, 500);
  CHECK_EQ(server.available_for_write(), SIZE_MAX);
}

TEST(node_tcp_refuses_allocation_failure_then_reuses_slot) {
  Server server;
  server.set_max_clients(1);
  server.setup();
  fail_allocation = true;
  server.connect();
  fail_allocation = false;
  CHECK_EQ(AsyncClient::live, 0);
  CHECK_EQ(live_buffers, 1);
  auto *client = server.connect();
  server.connect();
  CHECK_EQ(AsyncClient::live, 1);
  CHECK_EQ(live_buffers, 2);
  client->finish();
  CHECK_EQ(live_buffers, 1);
}

TEST(node_tcp_reaps_missing_disconnect_and_idle_client) {
  Server server;
  server.set_idle_timeout(300000);
  fake_ms = UINT32_MAX - 100;
  server.setup();
  server.connect()->connected = false;
  auto *client = server.connect();
  CHECK_EQ(AsyncClient::live, 1);
  fake_ms += 300001;
  server.loop();
  CHECK_EQ(server.available_for_write(), SIZE_MAX);
  client->tick();
  CHECK_EQ(AsyncClient::live, 0);
  CHECK_EQ(live_buffers, 1);
}

TEST(node_tcp_slow_reader_drops_whole_line_and_fast_reader_keeps_order) {
  Server server;
  server.set_tx_buffer_size(8);
  server.setup();
  auto *slow = server.connect();
  auto *fast = server.connect();
  fast->room = 100;
  fast->send_ok = false;
  const uint8_t first[] = {'a','b','c','d','\n'};
  const uint8_t next[] = {'e','f','g','\n'};
  server.write_array(first, sizeof(first));
  CHECK_EQ(server.available_for_write(), 3);
  server.write_array(next, sizeof(next));
  CHECK_EQ(server.dropped(), 4);
  slow->room = 3;
  server.loop();
  slow->room = 8;
  server.loop();
  CHECK(slow->sent == "abcd\n");
  CHECK(fast->sent == "abcd\nefg\n");
  slow->finish();
  fast->finish();
}

TEST(node_tcp_rx_overflow_keeps_newest_bytes_across_wrap) {
  Server server;
  server.set_rx_buffer_size(4);
  server.setup();
  auto *client = server.connect();
  uint8_t data[] = {1, 2, 3, 4, 5, 6};
  client->receive(client->receive_arg, client, data, 3);
  client->receive(client->receive_arg, client, data + 3, 3);
  uint8_t out[4]{};
  CHECK_EQ(server.available(), 4);
  CHECK(server.read_array(out, sizeof(out)));
  CHECK(std::equal(out, out + 4, data + 2));
  CHECK_EQ(server.available(), 0);
  client->finish();
}
