#pragma once

#include <cstddef>
#include <cstdint>

constexpr int U_FLASH = 0;

struct FakeUpdate {
  unsigned begins = 0;
  unsigned aborts = 0;
  unsigned ends = 0;
  size_t written = 0;
  bool verify = true;
  bool begin(size_t, int) {
    ++begins;
    return true;
  }
  size_t write(uint8_t *, size_t length) {
    written += length;
    return length;
  }
  bool end() {
    ++ends;
    return verify;
  }
  void abort() { ++aborts; }
};
inline FakeUpdate Update;
