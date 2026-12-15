// Log ring (R7, 2026-12-15) — the last 200 `steering` /
// `InfinitESP` log lines in RAM, replayed to the console by the HA
// "Dump Log" button. Pins the mechanics only: capacity/wrap order,
// per-line truncation, tag filter, level letters. The ESPHome side
// (logger callback registration, dump) is a thin shell over this
// and is proven by the ESPHome compile, not here.
#include <cstdint>
#include <cstring>
#include <string>

#include "framework.h"
#include "log_ring.h"

using namespace infinitesp_core;

namespace {

void push_line(LogRing &ring, uint8_t level, const char *tag, const char *msg) {
  ring.push(level, tag, msg, std::strlen(msg));
}

}  // namespace

TEST(log_ring_empty) {
  LogRing ring;
  CHECK(ring.empty());
  CHECK_EQ(ring.size(), 0);
  CHECK(ring.oldest(0) == nullptr);
  CHECK(ring.oldest(1) == nullptr);
}

TEST(log_ring_keeps_format_and_oldest_first) {
  LogRing ring;
  push_line(ring, 2, "steering", "sensor invalid - no steering");
  push_line(ring, 3, "InfinitESP", "SAM Address=0x92");
  push_line(ring, 1, "steering", "nursery law write refused by a hub guard");
  CHECK_EQ(ring.size(), 3);
  CHECK(std::string(ring.oldest(0)) == "W [steering] sensor invalid - no steering");
  CHECK(std::string(ring.oldest(1)) == "I [InfinitESP] SAM Address=0x92");
  CHECK(std::string(ring.oldest(2)) == "E [steering] nursery law write refused by a hub guard");
  CHECK(ring.oldest(3) == nullptr);
}

TEST(log_ring_wraps_and_evicts_oldest) {
  LogRing ring;
  for (int i = 0; i < 205; i++) {
    std::string msg = "line " + std::to_string(i);
    push_line(ring, 3, "steering", msg.c_str());
  }
  CHECK_EQ(ring.size(), kLogRingCapacity);
  CHECK_EQ(ring.size(), 200);
  // The first five lines were evicted; the oldest kept is line 5.
  CHECK(std::string(ring.oldest(0)) == "I [steering] line 5");
  CHECK(std::string(ring.oldest(1)) == "I [steering] line 6");
  CHECK(std::string(ring.oldest(199)) == "I [steering] line 204");
  CHECK(ring.oldest(200) == nullptr);
}

TEST(log_ring_exactly_at_capacity_keeps_all) {
  LogRing ring;
  for (int i = 0; i < 200; i++) {
    std::string msg = "line " + std::to_string(i);
    push_line(ring, 3, "InfinitESP", msg.c_str());
  }
  CHECK_EQ(ring.size(), 200);
  CHECK(std::string(ring.oldest(0)) == "I [InfinitESP] line 0");
  CHECK(std::string(ring.oldest(199)) == "I [InfinitESP] line 199");
  // One more push evicts exactly the oldest.
  push_line(ring, 3, "InfinitESP", "line 200");
  CHECK_EQ(ring.size(), 200);
  CHECK(std::string(ring.oldest(0)) == "I [InfinitESP] line 1");
  CHECK(std::string(ring.oldest(199)) == "I [InfinitESP] line 200");
}

TEST(log_ring_truncates_long_lines_without_overflow) {
  LogRing ring;
  // 300-char message: the stored line must fit the 120-byte slot
  // (119 chars + NUL) and must not spill into the next slot.
  std::string big(300, 'x');
  push_line(ring, 2, "steering", big.c_str());
  push_line(ring, 3, "steering", "after");
  CHECK_EQ(ring.size(), 2);
  const char *first = ring.oldest(0);
  CHECK(std::strlen(first) == kLogRingLineMax - 1);
  CHECK(std::strlen(first) == 119);
  CHECK(std::string(first).rfind("W [steering] ", 0) == 0);
  // The whole stored line is x's after the 13-char prefix.
  CHECK(std::string(first).substr(13) == std::string(119 - 13, 'x'));
  CHECK(std::string(ring.oldest(1)) == "I [steering] after");
}

TEST(log_ring_long_tag_is_filtered_before_format) {
  LogRing ring;
  // A pathological 200-char tag must never reach the formatter:
  // the filter runs before any formatting work, so the ring stays
  // empty instead of storing a truncated line.
  std::string tag(200, 't');
  ring.push(3, tag.c_str(), "msg", 3);
  CHECK(ring.empty());
}

TEST(log_ring_tag_filter) {
  CHECK(log_ring_wants_tag("steering"));
  CHECK(log_ring_wants_tag("InfinitESP"));
  CHECK(!log_ring_wants_tag("node"));
  CHECK(!log_ring_wants_tag("fan_circ"));
  CHECK(!log_ring_wants_tag("log_ring"));
  CHECK(!log_ring_wants_tag(""));
  CHECK(!log_ring_wants_tag(nullptr));
  CHECK(!log_ring_wants_tag("Steering"));
  CHECK(!log_ring_wants_tag("infinitesp"));

  // Through push(): unwanted tags never occupy a slot.
  LogRing ring;
  push_line(ring, 3, "node", "firmware node-fw build 36");
  push_line(ring, 3, "log_ring", "--- log dump ---");
  push_line(ring, 3, "api", "connected");
  CHECK(ring.empty());
  push_line(ring, 3, "steering", "kept");
  CHECK_EQ(ring.size(), 1);
}

TEST(log_ring_level_letters) {
  CHECK_EQ(log_ring_level_char(0), '?');
  CHECK_EQ(log_ring_level_char(1), 'E');
  CHECK_EQ(log_ring_level_char(2), 'W');
  CHECK_EQ(log_ring_level_char(3), 'I');
  CHECK_EQ(log_ring_level_char(4), 'C');
  CHECK_EQ(log_ring_level_char(5), 'D');
  CHECK_EQ(log_ring_level_char(6), 'V');
  CHECK_EQ(log_ring_level_char(7), 'V');
  CHECK_EQ(log_ring_level_char(99), '?');
}

TEST(log_ring_clear) {
  LogRing ring;
  push_line(ring, 3, "steering", "one");
  push_line(ring, 3, "steering", "two");
  CHECK_EQ(ring.size(), 2);
  ring.clear();
  CHECK(ring.empty());
  CHECK_EQ(ring.size(), 0);
  CHECK(ring.oldest(0) == nullptr);
  // The ring is usable again after clear.
  push_line(ring, 2, "InfinitESP", "back");
  CHECK_EQ(ring.size(), 1);
  CHECK(std::string(ring.oldest(0)) == "W [InfinitESP] back");
}

TEST(log_ring_ram_budget) {
  // The whole RAM cost is the fixed slot array: capacity x line
  // bytes. If either number grows, this test forces the new budget
  // to be stated here instead of slipping in silently. The +2
  // size_t is head/count: 16 bytes on this 64-bit host, 8 on the
  // 32-bit ESP32 — so the on-node worst case is 24,000 + 8 =
  // 24,008 bytes (~23.4 KiB), as stated in log_ring.h.
  CHECK_EQ(kLogRingCapacity, 200);
  CHECK_EQ(kLogRingLineMax, 120);
  CHECK_EQ(sizeof(LogRing), 200 * 120 + 2 * sizeof(size_t));
}
