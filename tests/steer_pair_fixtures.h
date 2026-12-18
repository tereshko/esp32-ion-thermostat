#pragma once
#include "infinitesp_core.h"

inline int fixture_next(int state, float sensor, float reference, int comp, int rpm, int stored,
                        float on = infinitesp_core::kSteerOnOffsetDefault,
                        float off = infinitesp_core::kSteerOffOffsetDefault) {
  // Fixtures below express the distance from the active threshold. Give
  // heat and cool independent targets 4 F apart.
  const float h = std::min(reference, 95.0f);
  const float c = h + 4;
  if (sensor < reference)
    sensor += h - reference;
  else if (sensor > reference)
    sensor += c - reference;
  return infinitesp_core::steer_next_state(state, sensor, h, c, 4, comp, rpm, stored, on, off);
}
inline std::pair<int,int> fixture_pair(int state, float reference) {
  const float h = std::max(40.0f, std::min(96.0f, reference));
  return infinitesp_core::steer_pair(state, h, std::min(99.0f, h + 4), 4);
}
inline infinitesp_core::SteerOffReset fixture_reset(int mode, float reference) {
  // Keep the old single-active-side boundary cases, with a distinct other
  // target. For paired modes use the nearest valid H/C at the band rails.
  const float active = std::max(40.0f, std::min(99.0f, reference));
  float heat = std::max(40.0f, std::min(96.0f, active));
  float cool = heat + 3;
  if (mode == infinitesp_core::kModeHeat) heat = active;
  if (mode == infinitesp_core::kModeCool) cool = active;
  return infinitesp_core::steer_off_reset(mode, heat, cool);
}
