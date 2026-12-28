#include "framework.h"
#include "infinitesp_core.h"
#include "../firmware/components/bus_jsonl/line_queue.h"

TEST(node_rx_reuses_payload_across_wire_lengths) {
  using namespace infinitesp_core;
  BusFrame frame;
  frame.reserve_payload();
  const auto *storage = frame.payload.data();
  for (size_t len : {255u, 0u, 3u, 150u, 1u, 255u}) {
    const std::vector<uint8_t> data(len, 0xA5);
    const auto wire = build_frame(0x92, 0, 0x20, 0, 6, data);
    CHECK(parse_frame(wire.data(), wire.size(), frame));
    CHECK(frame.payload == data);
    CHECK(frame.payload.data() == storage);
  }
}

TEST(node_log_queue_recovers_after_burst) {
  esphome::bus_jsonl::NodeLineQueue queue;
  const std::string line(512, 'A');
  for (int i = 0; i < 4; ++i) CHECK_EQ(queue.push(line.data(), line.size()), 0);
  CHECK_EQ(queue.bytes(), 2048);
  CHECK_EQ(queue.push("new", 3), 1);
  for (int i = 0; i < 3; ++i) CHECK(queue.drain_one([](const uint8_t *, size_t) {}));
  std::string last;
  CHECK(queue.drain_one([&](const uint8_t *data, size_t n) {
    last.append(reinterpret_cast<const char *>(data), n);
  }));
  CHECK(last == "new");
  CHECK(queue.empty());
}
