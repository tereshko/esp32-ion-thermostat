#pragma once

// One cached bus register. Header-only, no ESPHome includes, so
// tests/test_node_logger_memory.cpp can check it.

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include "infinitesp_core.h"

namespace esphome {
namespace infinitesp {

// The data and its freshness stamp share one map node. Up to build 67 the
// stamp had a map of its own, a second heap block for nearly every register.
struct CachedRegister {
  // Monotonic time of the last store from a real bus frame. Only valid
  // when `stamped`: a seeded or written-through register was never
  // confirmed by the bus, and zero is a legal time.
  uint64_t last_ms{0};
  std::vector<uint8_t> data;
  bool stamped{false};

  void stamp(uint64_t now_ms) {
    last_ms = now_ms;
    stamped = true;
  }
  bool fresh(uint64_t now_ms, uint32_t max_age_ms) const {
    return infinitesp_core::cache_is_fresh(stamped, now_ms, last_ms, max_age_ms);
  }
  // UINT32_MAX when the bus never confirmed the register.
  uint32_t age_ms(uint64_t now_ms) const {
    return stamped ? infinitesp_core::age_ms_sat(now_ms, last_ms) : UINT32_MAX;
  }
};

// address → (register_key → register)
using RegisterCache = std::map<uint8_t, std::map<uint16_t, CachedRegister>>;

// Null when the register was never stored.
inline const CachedRegister *find_register(const RegisterCache &cache, uint8_t addr, uint16_t key) {
  auto dev_it = cache.find(addr);
  if (dev_it == cache.end())
    return nullptr;
  auto reg_it = dev_it->second.find(key);
  return reg_it != dev_it->second.end() ? &reg_it->second : nullptr;
}

}  // namespace infinitesp
}  // namespace esphome
