#pragma once

// Record of the last allocation that failed. Header-only, no ESPHome or
// IDF includes, so tests/test_alloc_failure.cpp can check it.

#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace esphome::heap_watch {

// Lives in RTC memory that survives a panic but holds random bytes after
// power-on, hence the magic number and the checksum.
struct AllocFailure {
  static constexpr uint32_t MAGIC = 0x48573637;

  uint32_t magic;
  uint32_t count;  // failures since boot, this one included
  uint32_t size;
  uint32_t caps;
  uint32_t uptime_ms;
  uint32_t free_bytes;
  uint32_t largest_block;
  char function[32];
  uint32_t checksum;

  uint32_t compute_checksum() const {
    uint32_t hash = 2166136261u;  // FNV-1a
    const auto *bytes = reinterpret_cast<const uint8_t *>(this);
    for (size_t i = 0; i < offsetof(AllocFailure, checksum); i++)
      hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
  }
  bool valid() const { return magic == MAGIC && checksum == compute_checksum(); }
  void clear() { magic = 0; }

  void set_function(const char *name) {
    size_t i = 0;
    for (; name != nullptr && name[i] != '\0' && i < sizeof(function) - 1; i++)
      function[i] = name[i];
    for (; i < sizeof(function); i++)
      function[i] = '\0';
  }
  // Call last: makes the record valid.
  void seal() {
    magic = MAGIC;
    checksum = compute_checksum();
  }

  int format(char *out, size_t out_size, const char *when) const {
    return snprintf(out, out_size,
                    "%s: %" PRIu32 " bytes (caps 0x%" PRIx32 ") in %s at %" PRIu32 " s, free %" PRIu32
                    ", largest %" PRIu32 ", failures %" PRIu32,
                    when, size, caps, function, uptime_ms / 1000, free_bytes, largest_block, count);
  }
};

}  // namespace esphome::heap_watch
