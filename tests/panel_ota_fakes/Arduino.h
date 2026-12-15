#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#define PROGMEM
using String = std::string;
using std::min;

inline uint32_t ota_test_now;
inline uint32_t millis() { return ota_test_now; }

struct FakeEsp {
  unsigned restarts = 0;
  void restart() { ++restarts; }
};
inline FakeEsp ESP;
