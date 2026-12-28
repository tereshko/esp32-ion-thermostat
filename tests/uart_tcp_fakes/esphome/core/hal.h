#pragma once
#include <cstdint>
inline uint32_t fake_ms = 0;
inline uint32_t millis() { return fake_ms; }
