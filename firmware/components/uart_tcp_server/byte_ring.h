#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include "esp_heap_caps.h"

namespace esphome::uart_tcp_server {

/// Byte ring with an allocation that can fail. Not thread-safe: the owner
/// holds the server mutex. operator new is not used because it aborts on
/// this toolchain when memory runs out, even with std::nothrow.
class ByteRing {
 public:
  ByteRing() = default;
  ByteRing(const ByteRing &) = delete;
  ByteRing &operator=(const ByteRing &) = delete;
  ~ByteRing() { release(); }

  bool allocate(size_t size) {
    release();
#ifdef CONFIG_SPIRAM_USE_MALLOC
    // TCP queues are copied into lwIP, so neither RX nor TX needs DMA.
    // Prefer PSRAM even for heap_caps allocations, which bypass malloc's cutoff.
    buf_ = static_cast<uint8_t *>(heap_caps_malloc_prefer(
        size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT));
#else
    buf_ = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_8BIT));
#endif
    capacity_ = buf_ != nullptr ? size : 0;
    return buf_ != nullptr;
  }
  void release() {
    heap_caps_free(buf_);
    buf_ = nullptr;
    capacity_ = head_ = used_ = 0;
  }

  size_t capacity() const { return capacity_; }
  size_t available() const { return used_; }
  size_t free_space() const { return capacity_ - used_; }

  /// Append as much as fits. Returns the count taken.
  size_t write(const uint8_t *data, size_t len) {
    len = std::min(len, free_space());
    for (size_t i = 0; i < len; i++)
      buf_[(head_ + used_ + i) % capacity_] = data[i];
    used_ += len;
    return len;
  }
  /// Copy up to len of the oldest bytes without consuming them.
  size_t peek(uint8_t *data, size_t len) const {
    len = std::min(len, used_);
    for (size_t i = 0; i < len; i++)
      data[i] = buf_[(head_ + i) % capacity_];
    return len;
  }
  /// Drop up to len of the oldest bytes.
  void consume(size_t len) {
    len = std::min(len, used_);
    if (len == 0)
      return;
    head_ = (head_ + len) % capacity_;
    used_ -= len;
  }
  size_t read(uint8_t *data, size_t len) {
    len = peek(data, len);
    consume(len);
    return len;
  }

 private:
  uint8_t *buf_{nullptr};
  size_t capacity_{0}, head_{0}, used_{0};
};

}  // namespace esphome::uart_tcp_server
