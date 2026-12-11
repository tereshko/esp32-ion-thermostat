/* Panel clock: pure formatting / timezone / manual-edit logic.
 *
 * Header-only and free of Arduino/LVGL so the host test suite
 * covers it directly (tests/test_panel_clock.cpp). The radio
 * side (SNTP, NVS, setenv/tzset, settimeofday) lives in
 * net.cpp; the screens live in ui.cpp. */
#pragma once

#include <cstdio>
#include <cstring>

namespace panel_clock {

/* ---- 12/24-hour formatting ---- */

/* 0..23 -> 1..12 plus the PM flag. Edges: 0 -> 12 AM,
 * 12 -> 12 PM, 13 -> 1 PM. */
inline int hour12_from_24(int hour24, bool &pm) {
  pm = hour24 >= 12;
  int h = hour24 % 12;
  return h == 0 ? 12 : h;
}

/* 1..12 + PM flag -> 0..23. Edges: 12 AM -> 0, 12 PM -> 12. */
inline int hour24_from_12(int hour12, bool pm) {
  int h = hour12 % 12;
  return pm ? h + 12 : h;
}

struct ClockText {
  char hm[6];    /* "7:05" (12-hour) or "19:05" / "07:05" (24-hour) */
  char ampm[3];  /* "AM" / "PM", empty in 24-hour mode */
};

/* Format a wall time for the standby clock. 12-hour drops the
 * leading zero and reports AM/PM separately (the screen draws
 * it smaller, beside the digits); 24-hour is zero-padded
 * HH:MM. Returns false on out-of-range input and leaves the
 * output untouched — the caller keeps its "--:--". */
inline bool format(int hour24, int minute, bool use12, ClockText &out) {
  if (hour24 < 0 || hour24 > 23 || minute < 0 || minute > 59) return false;
  if (use12) {
    bool pm;
    int h = hour12_from_24(hour24, pm);
    std::snprintf(out.hm, sizeof(out.hm), "%d:%02d", h, minute);
    std::snprintf(out.ampm, sizeof(out.ampm), "%s", pm ? "PM" : "AM");
  } else {
    std::snprintf(out.hm, sizeof(out.hm), "%02d:%02d", hour24, minute);
    out.ampm[0] = '\0';
  }
  return true;
}

/* ---- manual editor stepping (wraps, no carry) ---- */

inline int step_hour24(int hour24, int delta) {
  int h = (hour24 + delta) % 24;
  return h < 0 ? h + 24 : h;
}
inline int step_minute(int minute, int delta) {
  int m = (minute + delta) % 60;
  return m < 0 ? m + 60 : m;
}

/* ---- IANA timezone -> POSIX TZ string ----
 * newlib's tzset() takes a POSIX TZ string, not an IANA name,
 * and the panel carries no tzdata. The table covers the US
 * zones (the ZIP code that feeds it is a US ZIP) plus a few
 * common others. Rules are the current US federal rules
 * (DST from the second Sunday of March to the first Sunday
 * of November) unless the zone does not observe DST.
 * Returns nullptr for an unknown zone: the caller falls back
 * to a fixed offset (fixed_offset_posix below), which is
 * correct until the next DST transition and then off by an
 * hour — a documented limitation, not a silent one. */
inline const char *posix_tz_for_iana(const char *iana) {
  if (!iana || !iana[0]) return nullptr;
  struct Row { const char *iana; const char *posix; };
  static const Row rows[] = {
    {"America/New_York",    "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Detroit",     "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Toronto",     "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Chicago",     "CST6CDT,M3.2.0,M11.1.0"},
    {"America/Winnipeg",    "CST6CDT,M3.2.0,M11.1.0"},
    {"America/Denver",      "MST7MDT,M3.2.0,M11.1.0"},
    {"America/Boise",       "MST7MDT,M3.2.0,M11.1.0"},
    {"America/Edmonton",    "MST7MDT,M3.2.0,M11.1.0"},
    {"America/Phoenix",     "MST7"},
    {"America/Los_Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {"America/Vancouver",   "PST8PDT,M3.2.0,M11.1.0"},
    {"America/Anchorage",   "AKST9AKDT,M3.2.0,M11.1.0"},
    {"America/Juneau",      "AKST9AKDT,M3.2.0,M11.1.0"},
    {"America/Nome",        "AKST9AKDT,M3.2.0,M11.1.0"},
    {"Pacific/Honolulu",    "HST10"},
    {"America/Puerto_Rico", "AST4"},
    {"America/Halifax",     "AST4ADT,M3.2.0,M11.1.0"},
    {"America/St_Johns",    "NST3:30NDT,M3.2.0,M11.1.0"},
    {"America/Mexico_City", "CST6"},
    {"America/Bogota",      "<-05>5"},
    {"America/Sao_Paulo",   "<-03>3"},
    {"Europe/London",       "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Europe/Paris",        "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Berlin",       "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Asia/Tokyo",          "JST-9"},
    {"Australia/Sydney",    "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Pacific/Auckland",    "NZST-12NZDT,M9.5.0,M4.1.0/3"},
    {"UTC",                 "UTC0"},
    {"Etc/UTC",             "UTC0"},
  };
  for (const Row &r : rows)
    if (std::strcmp(iana, r.iana) == 0) return r.posix;
  return nullptr;
}

/* Fixed-offset POSIX TZ from a UTC offset in seconds (the
 * Open-Meteo forecast's utc_offset_seconds). POSIX offsets
 * are inverted: the value is what you ADD to local time to
 * get UTC, so UTC-5 (offset -18000) becomes "<-05>5" and
 * UTC+5:30 (offset 19800) becomes "<+0530>-5:30". No DST
 * rule — see the limitation note above. Returns false when
 * the offset is implausible (beyond +/-14 h) or the buffer
 * is too small. */
inline bool fixed_offset_posix(long offset_seconds, char *buf, size_t cap) {
  if (!buf || cap < 16) return false;
  if (offset_seconds < -14L * 3600 || offset_seconds > 14L * 3600) return false;
  long total = offset_seconds;
  char sign = total < 0 ? '-' : '+';
  long a = total < 0 ? -total : total;
  int hh = (int)(a / 3600);
  int mm = (int)((a % 3600) / 60);
  int ss = (int)(a % 60);
  /* POSIX offset field: inverted sign relative to UTC offset
   * (a negative UTC offset takes a bare positive field). */
  const char *psign = total <= 0 ? "" : "-";
  int n;
  if (ss)
    n = std::snprintf(buf, cap, "<%c%02d%02d%02d>%s%d:%02d:%02d",
                      sign, hh, mm, ss, psign, hh, mm, ss);
  else if (mm)
    n = std::snprintf(buf, cap, "<%c%02d%02d>%s%d:%02d",
                      sign, hh, mm, psign, hh, mm);
  else
    n = std::snprintf(buf, cap, "<%c%02d>%s%d", sign, hh, psign, hh);
  return n > 0 && (size_t)n < cap;
}

}  // namespace panel_clock
