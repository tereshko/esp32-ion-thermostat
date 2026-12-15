#pragma once

#include <cstdint>

inline uint32_t panel_test_now_ms;
inline uint32_t millis() { return panel_test_now_ms; }

using portMUX_TYPE = int;
constexpr portMUX_TYPE portMUX_INITIALIZER_UNLOCKED = 0;
inline void portENTER_CRITICAL(portMUX_TYPE *) {}
inline void portEXIT_CRITICAL(portMUX_TYPE *) {}

inline struct {
  void printf(const char *, ...) const {}
  void println(const char *) const {}
} Serial;
