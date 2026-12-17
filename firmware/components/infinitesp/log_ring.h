#pragma once

// Log ring (R7, 2026-12-15) — why this exists: the 2026-12-12 03:47
// no-heat incident could not be diagnosed after the fact because the
// log lines that explain a silent steering exit (sensor invalid, hub
// guard refusal, write refused) were gone by morning. The node keeps
// the last 100 `steering` / `InfinitESP` log lines in RAM so the HA
// "Dump Log" button can replay them to the console on demand. No
// SD/Flash: the node has neither wired up, and a diagnostic buffer
// must never wear flash or block the bus loop on I/O.
//
// RAM cost (worst case, fixed at compile time, no heap): 100 lines x
// 120 bytes = 12,000 bytes for the lines + head/count (8 bytes) =
// 12,008 bytes, about 11.7 KiB. That is the whole cost: the ring
// never grows, never allocates, and every line is truncated to fit,
// so a chatty bus can never eat more than this.
//
// Capacity was 200 lines (~23.4 KiB) in PR #46; halved to 100 on
// the owner's word (2026-12-15) after RAM hit 86.1% at that release.
// Pure C++ (no ESPHome includes): the ring mechanics are pinned by
// the host unit tests (tests/test_log_ring.cpp). The ESPHome side is
// two thin pieces in the InfinitESP component: setup() registers a
// logger callback that forwards lines here, and dump_log_ring()
// replays the ring to the log. The ring taps the same log path the
// steering lambda already writes through (ESP_LOGW "steering", ...),
// so the R1 early-return reasons land here with no second logging
// implementation to drift.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace infinitesp_core {

// Last N log lines kept, and the longest stored line (bytes, NUL
// included — 119 chars of text). 100 x 120 is the whole RAM budget
// (see the header comment); raise either number only with a fresh
// RAM measurement on the node.
inline constexpr size_t kLogRingCapacity = 100;
inline constexpr size_t kLogRingLineMax = 120;

// Which log tags the ring keeps. Only the two tags that diagnose a
// silent steering exit: the steering law's own lines ("steering")
// and the bus component's lines ("InfinitESP"). Everything else —
// Wi-Fi, BLE tracker, api, the dump's own "log_ring" lines — is
// dropped on arrival so the ring is never crowded out by chatter.
inline bool log_ring_wants_tag(const char *tag) {
  if (tag == nullptr) return false;
  return std::strcmp(tag, "steering") == 0 || std::strcmp(tag, "InfinitESP") == 0;
}

// Level gate the component applies before push(). The "InfinitESP" tag
// logs every frame at DEBUG/VERBOSE, and the logger default is DEBUG, so
// without this gate the 100-line ring rolled over within a minute or two
// and the steering lines it exists to keep were gone. Keep ERROR..INFO
// (levels 1-3); drop CONFIG/DEBUG/VERBOSE.
inline bool log_ring_wants_level(uint8_t level) { return level >= 1 && level <= 3; }

// One-letter level for a stored line, matching the ESPHome console
// letters (esphome/core/log.h: 0 NONE, 1 ERROR, 2 WARN, 3 INFO,
// 4 CONFIG, 5 DEBUG, 6 VERBOSE, 7 VERY_VERBOSE).
inline char log_ring_level_char(uint8_t level) {
  switch (level) {
    case 1:
      return 'E';
    case 2:
      return 'W';
    case 3:
      return 'I';
    case 4:
      return 'C';
    case 5:
      return 'D';
    case 6:  // fall through — very-verbose is still a debug line
    case 7:
      return 'V';
    default:
      return '?';
  }
}

class LogRing {
 public:
  // Store one log line, formatted "L [tag] message" and truncated to
  // kLogRingLineMax - 1 chars. Lines with an unwanted tag are dropped.
  // Runs inside the ESPHome logger callback: it must never log (that
  // would recurse into the callback) and never allocate.
  void push(uint8_t level, const char *tag, const char *message, size_t message_len) {
    if (!log_ring_wants_tag(tag)) return;
    if (message == nullptr) message = "";
    // %.*s honours message_len, so a message that is not
    // NUL-terminated inside the length is still copied safely.
    const int msg_len = message_len > 0x7fffffffU ? 0x7fffffff : (int) message_len;
    std::snprintf(lines_[head_].data(), kLogRingLineMax, "%c [%s] %.*s",
                  log_ring_level_char(level), tag, msg_len, message);
    head_ = (head_ + 1) % kLogRingCapacity;
    if (count_ < kLogRingCapacity) count_++;
  }

  size_t size() const { return count_; }
  bool empty() const { return count_ == 0; }
  void clear() {
    head_ = 0;
    count_ = 0;
  }

  // Oldest-first read: oldest(0) is the earliest kept line,
  // oldest(size() - 1) the newest. nullptr when i is out of range.
  // A push that lands mid-read (a log line from another task while
  // the dump is printing) can at worst duplicate or skip one line:
  // slots are fixed arrays and every index is taken mod capacity,
  // so a concurrent push can never run a read out of bounds.
  const char *oldest(size_t i) const {
    if (i >= count_) return nullptr;
    const size_t start = (head_ + kLogRingCapacity - count_) % kLogRingCapacity;
    return lines_[(start + i) % kLogRingCapacity].data();
  }

 private:
  std::array<std::array<char, kLogRingLineMax>, kLogRingCapacity> lines_{};
  size_t head_{0};   // next slot to overwrite
  size_t count_{0};  // lines kept, <= kLogRingCapacity
};

}  // namespace infinitesp_core
