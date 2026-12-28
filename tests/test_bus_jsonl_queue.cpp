#include "framework.h"
#include "../firmware/components/bus_jsonl/line_queue.h"
#include <deque>
#include <string>

using esphome::bus_jsonl::LineQueue;

namespace {
std::string drain(LineQueue &queue) {
  std::string result;
  queue.drain_one([&](const uint8_t *data, size_t size) {
    result.append(reinterpret_cast<const char *>(data), size);
  });
  return result;
}
}  // namespace

TEST(jsonl_frame_count_limit_preserves_newest_lines) {
  LineQueue queue;
  for (size_t i = 0; i < 49; ++i) {
    const auto line = std::to_string(i);
    CHECK_EQ(queue.push(line.data(), line.size()), i == 48 ? 1 : 0);
  }
  CHECK_EQ(queue.size(), 48);
  for (size_t i = 1; i < 49; ++i) CHECK(drain(queue) == std::to_string(i));
  CHECK(queue.empty());
  CHECK_EQ(queue.bytes(), 0);
}

TEST(jsonl_byte_limit_multiple_evictions_and_wrap) {
  LineQueue queue;
  const std::string line(512, 'x');
  for (int i = 0; i < 16; ++i) CHECK_EQ(queue.push(line.data(), line.size()), 0);
  CHECK_EQ(queue.bytes(), 8192);
  const std::string big(639, 'b');
  CHECK_EQ(queue.push(big.data(), big.size()), 2);
  for (int i = 0; i < 14; ++i) CHECK(drain(queue) == line);
  CHECK(drain(queue) == big);
  const std::string wrapped(8192, 'z');
  CHECK_EQ(queue.push(wrapped.data(), wrapped.size()), 0);
  CHECK_EQ(queue.push(wrapped.data(), wrapped.size() + 1), 1);
  CHECK(drain(queue) == wrapped);
  CHECK(!queue.drain_one([](const uint8_t *, size_t) {}));
}

TEST(jsonl_long_capture_matches_string_queue) {
  LineQueue queue;
  std::deque<std::string> reference;
  size_t bytes = 0;
  uint32_t seed = 1234;
  for (int i = 0; i < 100000; ++i) {
    seed = seed * 1664525u + 1013904223u;
    const size_t length = 60 + (seed % 580);
    std::string line = std::to_string(i);
    line.resize(length, static_cast<char>(seed >> 24));
    size_t dropped = 0;
    while (reference.size() == 48 || bytes + length > 8192) {
      bytes -= reference.front().size();
      reference.pop_front();
      ++dropped;
    }
    CHECK_EQ(queue.push(line.data(), length), dropped);
    reference.push_back(line);
    bytes += length;
    if (seed & 0x10000) {
      CHECK(drain(queue) == reference.front());
      bytes -= reference.front().size();
      reference.pop_front();
    }
    CHECK_EQ(queue.size(), reference.size());
    CHECK_EQ(queue.bytes(), bytes);
  }
  for (const auto &line : reference) CHECK(drain(queue) == line);
  CHECK(queue.empty());
}
