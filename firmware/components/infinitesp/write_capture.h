#pragma once

// Fixed ring of recent WRITE frames for REPORT? (writes[]). Header-only,
// no ESPHome includes, so tests/test_node_tx_memory.cpp can check it.

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace infinitesp {

// Build 66 kept these in a std::deque of vectors and panicked in
// operator new while logging a frame. All records now share one byte pool,
// so a push never touches the heap. When the pool runs out the oldest
// records go whole; a payload is never cut short.
class WriteCaptureRing {
 public:
  static constexpr size_t MAX_RECORDS = 32;
  // 12 minutes of real traffic peaked at 288 bytes per 32 writes. Two
  // frames of the largest legal payload (255) fit as well.
  static constexpr size_t MAX_BYTES = 512;

  struct Record {
    uint8_t src;
    uint8_t dst;
    uint16_t reg_key;
    uint8_t length;
  };

  size_t size() const { return count_; }
  size_t bytes() const { return used_; }
  // Records lost early because the pool was full. Rolling past MAX_RECORDS
  // is the ring's normal limit and is not counted.
  uint32_t dropped() const { return dropped_; }
  // Sequence number of record 0. It keeps counting as old records leave.
  uint32_t first_sequence() const { return total_ - (uint32_t) count_; }

  void push(uint8_t src, uint8_t dst, uint16_t reg_key, const uint8_t *data, uint8_t length) {
    if (count_ == MAX_RECORDS)
      pop_oldest_();
    while (used_ + length > MAX_BYTES) {
      pop_oldest_();
      dropped_++;
    }
    size_t tail = (head_ + used_) % MAX_BYTES;
    for (size_t i = 0; i < length; i++)
      pool_[(tail + i) % MAX_BYTES] = data[i];
    records_[(first_ + count_) % MAX_RECORDS] = {src, dst, reg_key, length};
    count_++;
    total_++;
    used_ += length;
  }

  // Copies record `index` (0 = oldest) out. The payload buffer must hold
  // UINT8_MAX bytes. False when there is no such record.
  bool get(size_t index, Record &record, uint8_t *payload) const {
    if (index >= count_)
      return false;
    size_t at = head_;
    for (size_t i = 0; i < index; i++)
      at += records_[(first_ + i) % MAX_RECORDS].length;
    record = records_[(first_ + index) % MAX_RECORDS];
    for (size_t i = 0; i < record.length; i++)
      payload[i] = pool_[(at + i) % MAX_BYTES];
    return true;
  }

 private:
  void pop_oldest_() {
    head_ = (head_ + records_[first_].length) % MAX_BYTES;
    used_ -= records_[first_].length;
    first_ = (first_ + 1) % MAX_RECORDS;
    count_--;
  }

  uint8_t pool_[MAX_BYTES];
  Record records_[MAX_RECORDS];
  size_t head_{0}, used_{0}, first_{0}, count_{0};
  uint32_t dropped_{0}, total_{0};
};

}  // namespace infinitesp
}  // namespace esphome
