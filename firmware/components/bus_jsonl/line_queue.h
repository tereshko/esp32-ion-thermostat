#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome {
namespace bus_jsonl {

// Single producer and consumer in the ESPHome loop. Keep lengths separately
// so the byte limit counts only payload, just as it did for the string queue.
template<size_t Capacity> class FixedLineQueue {
 public:
  static constexpr size_t MAX_LINES = 48;
  static constexpr size_t MAX_BYTES = Capacity;
  static_assert(Capacity > 0 && Capacity <= UINT16_MAX);

  bool empty() const { return count_ == 0; }
  size_t size() const { return count_; }
  size_t bytes() const { return used_; }

  // Return the number of lines discarded, including a rejected oversized line.
  size_t push(const char *line, size_t length) {
    if (length == 0 || length > MAX_BYTES) return 1;
    size_t dropped = 0;
    while (count_ == MAX_LINES || used_ + length > MAX_BYTES) {
      pop_();
      ++dropped;
    }
    const size_t tail = (head_ + used_) % MAX_BYTES;
    const size_t first = std::min(length, MAX_BYTES - tail);
    std::memcpy(data_.data() + tail, line, first);
    if (first < length) std::memcpy(data_.data(), line + first, length - first);
    lengths_[(first_line_ + count_) % MAX_LINES] = static_cast<uint16_t>(length);
    ++count_;
    used_ += length;
    return dropped;
  }

  // Drain one complete line. A wrapped line is sent in two contiguous pieces.
  template<typename Write> bool drain_one(Write write) {
    if (empty()) return false;
    const size_t length = lengths_[first_line_];
    const size_t first = std::min(length, MAX_BYTES - head_);
    write(data_.data() + head_, first);
    if (first < length) write(data_.data(), length - first);
    pop_();
    return true;
  }

 private:
  void pop_() {
    const size_t length = lengths_[first_line_];
    head_ = (head_ + length) % MAX_BYTES;
    used_ -= length;
    first_line_ = (first_line_ + 1) % MAX_LINES;
    --count_;
  }

  std::array<uint8_t, MAX_BYTES> data_;
  std::array<uint16_t, MAX_LINES> lengths_;
  size_t head_{0}, used_{0}, first_line_{0}, count_{0};
};

using LineQueue = FixedLineQueue<8192>;
using NodeLineQueue = FixedLineQueue<2048>;

}  // namespace bus_jsonl
}  // namespace esphome
