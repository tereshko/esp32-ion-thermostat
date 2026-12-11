/* Temperature display units: pure conversion / stepping logic.
 *
 * Storage is ALWAYS integer degrees Fahrenheit (the Ion bus and
 * every stored pair are F-native). Celsius is a display-only
 * conversion. Setpoints in Celsius step on the canonical
 * half-degree grid: each 0.5 C grid point maps to the nearest
 * stored F value, and a step moves to the next grid point's F
 * value. That makes repeated +/- steps return to the exact
 * starting F value once on the grid, with no drift accumulation
 * from rounding 0.5 C (= 0.9 F) into integer F each tap.
 *
 * Header-only, no Arduino/LVGL: tests/test_panel_units.cpp. */
#pragma once

#include <cmath>
#include <cstdio>

namespace panel_temp {

inline double f_to_c(double f) { return (f - 32.0) * 5.0 / 9.0; }
inline double c_to_f(double c) { return c * 9.0 / 5.0 + 32.0; }

/* Nearest half-degree C for a stored F setpoint, in tenths
 * (215 = 21.5 C). Half away from zero, matching lround. */
inline int c_half_tenths_from_f(int f) {
  return (int)std::lround(f_to_c((double)f) * 2.0) * 5;
}

/* Stored F for a half-degree C grid point given in tenths. */
inline int f_from_c_half_tenths(int c_tenths) {
  return (int)std::lround(c_to_f(c_tenths / 10.0));
}

/* One setpoint step. Fahrenheit: exactly +/-1 F. Celsius: move
 * to the adjacent canonical half-degree grid point (see file
 * header). Bounds are stored-F bounds; a step that would cross
 * a bound lands on the bound only when the bound itself is the
 * next grid point, otherwise it does not move — the caller
 * never sees a value outside [lo_f, hi_f]. */
inline int step_f(int f, int dir, int lo_f, int hi_f, bool celsius) {
  if (dir == 0) return f;
  dir = dir > 0 ? 1 : -1;
  if (!celsius) {
    int n = f + dir;
    return n < lo_f ? lo_f : (n > hi_f ? hi_f : n);
  }
  int grid = c_half_tenths_from_f(f);
  /* Walk the grid until the mapped F actually moves past the
   * current value in the step direction. From a grid point
   * this is exactly one half-degree; from an off-grid F value
   * (saved while in Fahrenheit) the first step lands on the
   * nearest grid point in that direction. */
  for (int i = 0; i < 8; i++) {
    grid += dir * 5;
    int n = f_from_c_half_tenths(grid);
    if ((dir > 0 && n > f) || (dir < 0 && n < f)) {
      if (n < lo_f || n > hi_f) return f;
      return n;
    }
  }
  return f;
}

/* Format a stored-F setpoint. Celsius shows the half-degree
 * grid value, trimming a trailing ".0" (21, 21.5). The degree
 * sign is optional for tight digit blocks. */
inline void format_setpoint_f(char *buf, size_t cap, int f, bool celsius,
                              bool degree) {
  if (!celsius) {
    std::snprintf(buf, cap, degree ? "%d°" : "%d", f);
    return;
  }
  int t = c_half_tenths_from_f(f);
  int whole = t / 10;
  int frac = t % 10;
  if (frac < 0) frac = -frac;
  if (frac == 0)
    std::snprintf(buf, cap, degree ? "%d°" : "%d", whole);
  else
    std::snprintf(buf, cap, degree ? "%d.%d°" : "%d.%d", whole, frac);
}

/* Format a measured temperature given in F. decimals applies
 * to both units (0 = whole degrees, 1 = tenths). */
inline void format_measured_f(char *buf, size_t cap, double f, bool celsius,
                              int decimals, bool degree) {
  double v = celsius ? f_to_c(f) : f;
  std::snprintf(buf, cap, degree ? "%.*f°" : "%.*f", decimals, v);
}

/* Format a measured temperature given in C (the SHT40). */
inline void format_measured_c(char *buf, size_t cap, double c, bool celsius,
                              int decimals, bool degree) {
  double v = celsius ? c : c_to_f(c);
  std::snprintf(buf, cap, degree ? "%.*f°" : "%.*f", decimals, v);
}

}  // namespace panel_temp
