#include "framework.h"
#include "../firmware/components/heap_watch/alloc_failure.h"
#include <cstring>
#include <string>

using esphome::heap_watch::AllocFailure;

TEST(node_rtc_rejects_unsealed_corrupt_and_consumed_records) {
  AllocFailure failure{};
  CHECK(!failure.valid());
  failure.size = 512;
  failure.seal();
  CHECK(failure.valid());
  for (size_t i = 0; i < sizeof(failure); ++i) {
    AllocFailure corrupt = failure;
    reinterpret_cast<uint8_t *>(&corrupt)[i] ^= 1;
    CHECK(!corrupt.valid());
  }
  failure.clear();
  CHECK(!failure.valid());
}

TEST(node_rtc_bounds_names_and_reports_heap_at_failure) {
  AllocFailure failure{};
  failure.set_function("0123456789012345678901234567890123456789");
  CHECK_EQ(std::strlen(failure.function), 31);
  failure.set_function(nullptr);
  for (char byte : failure.function) CHECK_EQ(byte, 0);
  failure.set_function("malloc");
  failure.size = 512;
  failure.count = 2;
  failure.caps = 0x804;
  failure.uptime_ms = 361999;
  failure.free_bytes = 4096;
  failure.largest_block = 256;
  failure.seal();
  char text[192];
  const int length = failure.format(text, sizeof(text), "previous");
  CHECK_EQ(length, std::strlen(text));
  CHECK(std::string(text) == "previous: 512 bytes (caps 0x804) in malloc at 361 s, free 4096, largest 256, failures 2");
  CHECK(failure.valid());
}
