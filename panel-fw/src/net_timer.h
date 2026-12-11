#pragma once

#include <stdint.h>

namespace panel_net {

struct Timer {
  uint32_t started_at = 0;
  bool active = false;

  void start(uint32_t now) { started_at = now; active = true; }
  void clear() { active = false; }
  bool elapsed(uint32_t now, uint32_t interval) const {
    return active && now - started_at >= interval;
  }
};

}  // namespace panel_net
