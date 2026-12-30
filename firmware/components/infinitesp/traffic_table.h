#pragma once

// Per-(src,dst,func,reg) frame counters for REPORT? (traffic[]).
// Header-only, no ESPHome includes, so tests/test_node_logger_memory.cpp
// can check it.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome {
namespace infinitesp {

// Up to build 67 this was a std::map: one small heap block per key, 127 of
// them within five minutes of real traffic. The table is a fixed sorted
// array instead, so a noisy or hostile bus cannot take heap through it.
class TrafficTable {
 public:
  // At the cap new keys are not tracked; known keys keep counting.
  static constexpr size_t MAX_KEYS = 256;
  static constexpr uint32_t MAX_COUNT = 0xFFFFFF;  // the counter stops here instead of wrapping

  struct Entry {
    uint8_t src;
    uint8_t dst;
    uint16_t reg_key;
    uint32_t func : 8;
    uint32_t count : 24;
  };

  void record(uint8_t src, uint8_t dst, uint8_t func, uint16_t reg_key) {
    const uint64_t key = order_(src, dst, func, reg_key);
    Entry *end = entries_.data() + size_;
    Entry *at = std::lower_bound(entries_.data(), end, key, [](const Entry &e, uint64_t k) {
      return order_(e.src, e.dst, e.func, e.reg_key) < k;
    });
    if (at != end && order_(at->src, at->dst, at->func, at->reg_key) == key) {
      if (at->count < MAX_COUNT)
        at->count++;
      return;
    }
    if (size_ == MAX_KEYS)
      return;
    std::move_backward(at, end, end + 1);
    at->src = src;
    at->dst = dst;
    at->reg_key = reg_key;
    at->func = func;
    at->count = 1;
    size_++;
  }

  size_t size() const { return size_; }
  // Sorted by src, dst, func, reg.
  const Entry *begin() const { return entries_.data(); }
  const Entry *end() const { return entries_.data() + size_; }

 private:
  static uint64_t order_(uint8_t src, uint8_t dst, uint8_t func, uint16_t reg_key) {
    return ((uint64_t) src << 32) | ((uint64_t) dst << 24) | ((uint64_t) func << 16) | reg_key;
  }

  std::array<Entry, MAX_KEYS> entries_;
  size_t size_{0};
};
static_assert(sizeof(TrafficTable::Entry) == 8, "the traffic table budget is 8 bytes per key");

}  // namespace infinitesp
}  // namespace esphome
