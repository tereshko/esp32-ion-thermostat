#pragma once

/* Minimal Arduino surface used by panel-fw/src/ui.cpp on a host.
 * This is deliberately not a general Arduino implementation: it only
 * supplies the symbols the real UI translation unit references. */

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>

class SerialClass {
 public:
  int printf(const char *format, ...) const {
    va_list args;
    va_start(args, format);
    const int result = std::vfprintf(stderr, format, args);
    va_end(args);
    return result;
  }

  void println(const char *text) const { std::fprintf(stderr, "%s\n", text); }
};

class EspClass {
 public:
  uint32_t getFreeHeap() const { return 1000000U; }
};

extern SerialClass Serial;
extern EspClass ESP;

uint32_t millis();
uint32_t micros();
