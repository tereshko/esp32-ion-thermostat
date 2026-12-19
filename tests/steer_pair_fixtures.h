#pragma once
#include "infinitesp_core.h"

// Fixtures translate a (target, sensor) pair into the law's
// absolute thresholds. The default hysteresis is the original
// D12 law: heat starts 0.7 below the target and stops 0.3
// below it (cool mirrors around the target). Explicit on/off
// arguments are the DISTANCES below the target, so a test
// written as (target, on, off) drives heat_on = target - on,
// heat_off = target - off — the same numbers the owner sets
// in HA, just expressed as distances for readability.
inline int fixture_next(int state, float sensor, float reference, int comp, int rpm, int stored,
                        float on = 0.7f, float off = 0.3f, float manual_heat = 75.0f,
                        float manual_cool = 79.0f, int stored_cool = 79, int mode = -1,
                        uint32_t row_age_ms = 0, int written_heat = -1, int written_cool = -1,
                        bool write_settled = true) {
  return infinitesp_core::steer_next_state(state, sensor, reference, reference - on, reference - off,
                                           comp, rpm, stored, stored_cool, manual_heat, manual_cool,
                                           mode, row_age_ms, written_heat, written_cool, write_settled);
}
inline std::pair<int,int> fixture_pair(int state, float reference, float manual_heat = 75.0f,
                                       float manual_cool = 79.0f) {
  const float t = std::max(40.0f, std::min(96.0f, reference));
  return infinitesp_core::steer_pair(state, t, manual_heat, manual_cool);
}
inline infinitesp_core::SteerOffReset fixture_reset(int mode, float reference) {
  return infinitesp_core::steer_off_reset(mode, reference);
}
