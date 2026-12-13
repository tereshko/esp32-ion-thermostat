#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "framework.h"
#include "../panel-fw/src/temp_units.h"
#include "../panel-fw/src/clock_fmt.h"
#include "../panel-fw/src/net_timer.h"
#include "../panel-fw/src/wifi_ssid.h"
#include "../panel-fw/src/weather_parse.h"

/* ---- temp_units.h: conversion boundaries ---- */

TEST(panel2_units_conversion_boundaries) {
  CHECK(panel_temp::f_to_c(32.0) == 0.0);
  CHECK(panel_temp::f_to_c(212.0) == 100.0);
  CHECK(panel_temp::c_to_f(0.0) == 32.0);
  CHECK(panel_temp::c_to_f(100.0) == 212.0);
  /* -40 is where the two scales meet. */
  CHECK(panel_temp::f_to_c(-40.0) == -40.0);
  CHECK(panel_temp::c_to_f(-40.0) == -40.0);
  /* Absolute zero, both directions. */
  CHECK(std::fabs(panel_temp::f_to_c(-459.67) - (-273.15)) < 1e-9);
  CHECK(std::fabs(panel_temp::c_to_f(-273.15) - (-459.67)) < 1e-9);
  /* Body temperature and the freezing point of water. */
  CHECK(std::fabs(panel_temp::f_to_c(98.6) - 37.0) < 1e-9);
  CHECK(std::fabs(panel_temp::c_to_f(37.0) - 98.6) < 1e-9);
  CHECK(std::fabs(panel_temp::f_to_c(0.0) - (-160.0 / 9.0)) < 1e-12);
}

TEST(panel2_units_half_tenths_grid_edges) {
  CHECK_EQ(panel_temp::c_half_tenths_from_f(32), 0);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(212), 1000);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(-40), -400);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(0), -180);   /* -17.78 C -> -18.0 */
  CHECK_EQ(panel_temp::c_half_tenths_from_f(50), 100);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(59), 150);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(68), 200);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(77), 250);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(86), 300);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(95), 350);
  CHECK_EQ(panel_temp::c_half_tenths_from_f(99), 370);
  CHECK_EQ(panel_temp::f_from_c_half_tenths(0), 32);
  CHECK_EQ(panel_temp::f_from_c_half_tenths(1000), 212);
  CHECK_EQ(panel_temp::f_from_c_half_tenths(-400), -40);
  CHECK_EQ(panel_temp::f_from_c_half_tenths(5), 33);     /* 0.5 C -> 32.9 F */
  CHECK_EQ(panel_temp::f_from_c_half_tenths(10), 34);    /* 1 C -> 33.8 F */
  CHECK_EQ(panel_temp::f_from_c_half_tenths(-5), 31);    /* -0.5 C -> 31.1 F */
  CHECK_EQ(panel_temp::f_from_c_half_tenths(15), 35);    /* 1.5 C -> 34.7 F */
  CHECK_EQ(panel_temp::f_from_c_half_tenths(-205), -5);  /* -20.5 C -> -4.9 F */
}

TEST(panel2_units_grid_monotone_and_roundtrip_full_range) {
  /* The half-degree grid is monotone: a warmer grid point never
   * maps to a colder stored F. */
  for (int t = -400; t < 1000; t += 5)
    CHECK(panel_temp::f_from_c_half_tenths(t) <=
          panel_temp::f_from_c_half_tenths(t + 5));
  /* Every stored F is on the grid (a multiple of 5 tenths). */
  for (int f = -40; f <= 212; f++)
    CHECK_EQ(panel_temp::c_half_tenths_from_f(f) % 5, 0);
  /* Round-trip F -> grid -> F is exact across the whole range
   * the panel can ever display, including negatives and the
   * boiling point: no drift from the 0.5 C = 0.9 F rounding. */
  for (int f = -40; f <= 212; f++)
    CHECK_EQ(panel_temp::f_from_c_half_tenths(panel_temp::c_half_tenths_from_f(f)), f);
}

TEST(panel2_units_step_celsius_walk_and_bounds) {
  /* Full walk up and back down: every step is exactly +1 / -1 F
   * and the walk returns to its start. */
  int v = 50;
  for (int i = 0; i < 49; i++) {
    v = panel_temp::step_f(v, 1, 50, 99, true);
    CHECK_EQ(v, 51 + i);
  }
  CHECK_EQ(v, 99);
  for (int i = 0; i < 49; i++) {
    v = panel_temp::step_f(v, -1, 50, 99, true);
    CHECK_EQ(v, 98 - i);
  }
  CHECK_EQ(v, 50);
  /* Heat bounds: 35 steps from 50 to 85, then the ceiling holds. */
  v = 50;
  for (int i = 0; i < 35; i++) v = panel_temp::step_f(v, 1, 50, 85, true);
  CHECK_EQ(v, 85);
  CHECK_EQ(panel_temp::step_f(v, 1, 50, 85, true), 85);
  CHECK_EQ(panel_temp::step_f(85, -1, 50, 85, true), 84);
  /* A step whose next grid point lies past a bound does not
   * move at all (the bound is not itself the next grid point). */
  CHECK_EQ(panel_temp::step_f(84, 1, 50, 84, true), 84);
  CHECK_EQ(panel_temp::step_f(98, 1, 50, 98, true), 98);
  CHECK_EQ(panel_temp::step_f(51, -1, 51, 99, true), 51);
  CHECK_EQ(panel_temp::step_f(99, -1, 50, 98, true), 98);
  /* ...while a step that lands exactly on the bound is allowed. */
  CHECK_EQ(panel_temp::step_f(50, 1, 51, 99, true), 51);
  CHECK_EQ(panel_temp::step_f(98, 1, 50, 99, true), 99);
  /* Direction normalisation: 0 means no move, any magnitude
   * means one step. */
  CHECK_EQ(panel_temp::step_f(70, 0, 50, 99, true), 70);
  CHECK_EQ(panel_temp::step_f(70, 2, 50, 99, true), 71);
  CHECK_EQ(panel_temp::step_f(70, -7, 50, 99, true), 69);
}

TEST(panel2_units_step_fahrenheit_dir_and_bounds) {
  CHECK_EQ(panel_temp::step_f(70, 0, 50, 85, false), 70);
  CHECK_EQ(panel_temp::step_f(70, 5, 50, 85, false), 71);
  CHECK_EQ(panel_temp::step_f(70, -9, 50, 85, false), 69);
  CHECK_EQ(panel_temp::step_f(50, -1, 50, 85, false), 50);
  CHECK_EQ(panel_temp::step_f(85, 1, 50, 85, false), 85);
  CHECK_EQ(panel_temp::step_f(99, 1, 50, 99, false), 99);
  CHECK_EQ(panel_temp::step_f(50, -1, 50, 99, false), 50);
  CHECK_EQ(panel_temp::step_f(50, 1, 50, 99, false), 51);
}

TEST(panel2_units_format_setpoint_edges) {
  char b[16];
  panel_temp::format_setpoint_f(b, sizeof(b), -40, true, true);
  CHECK(strcmp(b, "-40°") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), -5, true, true);
  CHECK(strcmp(b, "-20.5°") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), -5, true, false);
  CHECK(strcmp(b, "-20.5") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), -4, true, true);
  CHECK(strcmp(b, "-20°") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), 0, true, true);
  CHECK(strcmp(b, "-18°") == 0);   /* 0 F is -17.78 C, grid -18.0 */
  panel_temp::format_setpoint_f(b, sizeof(b), 1, true, true);
  CHECK(strcmp(b, "-17°") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), 32, true, false);
  CHECK(strcmp(b, "0") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), 212, true, true);
  CHECK(strcmp(b, "100°") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), 212, false, true);
  CHECK(strcmp(b, "212°") == 0);
  panel_temp::format_setpoint_f(b, sizeof(b), 0, false, false);
  CHECK(strcmp(b, "0") == 0);
  /* Small buffers truncate, never overflow. */
  panel_temp::format_setpoint_f(b, 3, 70, false, true);
  CHECK(strcmp(b, "70") == 0);
  panel_temp::format_setpoint_f(b, 2, 70, false, true);
  CHECK(strcmp(b, "7") == 0);
  panel_temp::format_setpoint_f(b, 1, 70, false, true);
  CHECK(strcmp(b, "") == 0);
}

TEST(panel2_units_format_measured_edges) {
  char b[16];
  panel_temp::format_measured_f(b, sizeof(b), 32.0, true, 0, true);
  CHECK(strcmp(b, "0°") == 0);
  panel_temp::format_measured_f(b, sizeof(b), 32.0, true, 1, true);
  CHECK(strcmp(b, "0.0°") == 0);
  panel_temp::format_measured_f(b, sizeof(b), -40.0, true, 1, false);
  CHECK(strcmp(b, "-40.0") == 0);
  panel_temp::format_measured_f(b, sizeof(b), -40.0, false, 0, true);
  CHECK(strcmp(b, "-40°") == 0);
  panel_temp::format_measured_f(b, sizeof(b), 212.0, true, 1, true);
  CHECK(strcmp(b, "100.0°") == 0);
  panel_temp::format_measured_f(b, sizeof(b), 72.5, true, 1, true);
  CHECK(strcmp(b, "22.5°") == 0);
  panel_temp::format_measured_f(b, sizeof(b), 98.6, true, 1, true);
  CHECK(strcmp(b, "37.0°") == 0);
  panel_temp::format_measured_f(b, sizeof(b), 98.6, false, 1, false);
  CHECK(strcmp(b, "98.6") == 0);
  panel_temp::format_measured_f(b, sizeof(b), 72.0, true, 2, true);
  CHECK(strcmp(b, "22.22°") == 0);
  panel_temp::format_measured_c(b, sizeof(b), 37.0, false, 1, true);
  CHECK(strcmp(b, "98.6°") == 0);
  panel_temp::format_measured_c(b, sizeof(b), 37.0, true, 1, false);
  CHECK(strcmp(b, "37.0") == 0);
  panel_temp::format_measured_c(b, sizeof(b), -40.0, false, 0, true);
  CHECK(strcmp(b, "-40°") == 0);
  panel_temp::format_measured_c(b, sizeof(b), 22.24, true, 1, true);
  CHECK(strcmp(b, "22.2°") == 0);
  panel_temp::format_measured_c(b, sizeof(b), 22.26, true, 1, true);
  CHECK(strcmp(b, "22.3°") == 0);
  panel_temp::format_measured_c(b, sizeof(b), 0.0, true, 0, false);
  CHECK(strcmp(b, "0") == 0);
  panel_temp::format_measured_c(b, sizeof(b), 100.0, false, 0, true);
  CHECK(strcmp(b, "212°") == 0);
}

/* ---- clock_fmt.h: 12/24 formatting for every hour ---- */

TEST(panel2_clock_format_all_hours_both_modes) {
  const int minutes[] = {0, 1, 5, 30, 59};
  for (int h = 0; h < 24; h++) {
    for (int m : minutes) {
      panel_clock::ClockText t;
      char want[8];
      /* 12-hour: no leading zero, AM/PM separate. */
      CHECK(panel_clock::format(h, m, true, t));
      int h12 = h % 12 == 0 ? 12 : h % 12;
      std::snprintf(want, sizeof(want), "%d:%02d", h12, m);
      CHECK(strcmp(t.hm, want) == 0);
      CHECK(strcmp(t.ampm, h < 12 ? "AM" : "PM") == 0);
      /* 24-hour: zero-padded, no AM/PM. */
      CHECK(panel_clock::format(h, m, false, t));
      std::snprintf(want, sizeof(want), "%02d:%02d", h, m);
      CHECK(strcmp(t.hm, want) == 0);
      CHECK(t.ampm[0] == '\0');
    }
  }
}

TEST(panel2_clock_format_rejects_and_keeps_dashdash) {
  const int bad[][2] = {{-1, 0}, {24, 0}, {100, 0}, {0, -1},
                        {0, 60},  {23, 60}, {100, 100}, {-5, -5}};
  for (const auto &in : bad) {
    panel_clock::ClockText t;
    strcpy(t.hm, "--:--");
    strcpy(t.ampm, "??");
    CHECK(!panel_clock::format(in[0], in[1], true, t));
    CHECK(strcmp(t.hm, "--:--") == 0);
    CHECK(strcmp(t.ampm, "??") == 0);
    CHECK(!panel_clock::format(in[0], in[1], false, t));
    CHECK(strcmp(t.hm, "--:--") == 0);
    CHECK(strcmp(t.ampm, "??") == 0);
  }
}

TEST(panel2_clock_step_large_deltas) {
  CHECK_EQ(panel_clock::step_hour24(23, 2), 1);
  CHECK_EQ(panel_clock::step_hour24(0, -25), 23);
  CHECK_EQ(panel_clock::step_hour24(5, 24), 5);
  CHECK_EQ(panel_clock::step_hour24(5, -24), 5);
  CHECK_EQ(panel_clock::step_hour24(12, 13), 1);
  CHECK_EQ(panel_clock::step_hour24(0, 25), 1);
  CHECK_EQ(panel_clock::step_minute(59, 61), 0);
  CHECK_EQ(panel_clock::step_minute(0, -61), 59);
  CHECK_EQ(panel_clock::step_minute(30, 60), 30);
  CHECK_EQ(panel_clock::step_minute(30, -60), 30);
  CHECK_EQ(panel_clock::step_minute(30, -31), 59);
  CHECK_EQ(panel_clock::step_minute(0, 1), 1);
  CHECK_EQ(panel_clock::step_minute(59, -1), 58);
}

TEST(panel2_clock_iana_full_table) {
  /* Every row of the table in clock_fmt.h, including the zones
   * the earlier suite did not spell out. */
  static const struct {
    const char *iana;
    const char *posix;
  } kZones[] = {
      {"America/New_York", "EST5EDT,M3.2.0,M11.1.0"},
      {"America/Detroit", "EST5EDT,M3.2.0,M11.1.0"},
      {"America/Toronto", "EST5EDT,M3.2.0,M11.1.0"},
      {"America/Chicago", "CST6CDT,M3.2.0,M11.1.0"},
      {"America/Winnipeg", "CST6CDT,M3.2.0,M11.1.0"},
      {"America/Denver", "MST7MDT,M3.2.0,M11.1.0"},
      {"America/Boise", "MST7MDT,M3.2.0,M11.1.0"},
      {"America/Edmonton", "MST7MDT,M3.2.0,M11.1.0"},
      {"America/Phoenix", "MST7"},
      {"America/Los_Angeles", "PST8PDT,M3.2.0,M11.1.0"},
      {"America/Vancouver", "PST8PDT,M3.2.0,M11.1.0"},
      {"America/Anchorage", "AKST9AKDT,M3.2.0,M11.1.0"},
      {"America/Juneau", "AKST9AKDT,M3.2.0,M11.1.0"},
      {"America/Nome", "AKST9AKDT,M3.2.0,M11.1.0"},
      {"Pacific/Honolulu", "HST10"},
      {"America/Puerto_Rico", "AST4"},
      {"America/Halifax", "AST4ADT,M3.2.0,M11.1.0"},
      {"America/St_Johns", "NST3:30NDT,M3.2.0,M11.1.0"},
      {"America/Mexico_City", "CST6"},
      {"America/Bogota", "<-05>5"},
      {"America/Sao_Paulo", "<-03>3"},
      {"Europe/London", "GMT0BST,M3.5.0/1,M10.5.0"},
      {"Europe/Paris", "CET-1CEST,M3.5.0,M10.5.0/3"},
      {"Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"},
      {"Asia/Tokyo", "JST-9"},
      {"Australia/Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
      {"Pacific/Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
      {"UTC", "UTC0"},
      {"Etc/UTC", "UTC0"},
  };
  for (const auto &z : kZones) {
    const char *got = panel_clock::posix_tz_for_iana(z.iana);
    CHECK(got != nullptr);
    if (got) CHECK(strcmp(got, z.posix) == 0);
  }
  /* Unknown zones fall back (nullptr): the caller uses the
   * fixed offset instead. Lookup is exact and case-sensitive. */
  const char *unknown[] = {"America/Nowhere", "america/new_york",
                           "America/New_York ", " America/New_York",
                           "America/New York",  "US/Eastern",
                           "EST",               "GMT",
                           "Europe/Madrid",     "America/Santiago",
                           "Asia/Shanghai",     "Australia/Perth",
                           "Pacific/Auckland "};
  for (const char *u : unknown)
    CHECK(panel_clock::posix_tz_for_iana(u) == nullptr);
  CHECK(panel_clock::posix_tz_for_iana("") == nullptr);
  CHECK(panel_clock::posix_tz_for_iana(nullptr) == nullptr);
}

TEST(panel2_clock_fixed_offset_edges) {
  char buf[32];
  CHECK(panel_clock::fixed_offset_posix(14L * 3600, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<+14>-14") == 0);
  CHECK(panel_clock::fixed_offset_posix(-14L * 3600, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<-14>14") == 0);
  CHECK(!panel_clock::fixed_offset_posix(14L * 3600 + 1, buf, sizeof(buf)));
  CHECK(!panel_clock::fixed_offset_posix(-14L * 3600 - 1, buf, sizeof(buf)));
  /* Offsets with seconds keep all three fields. */
  CHECK(panel_clock::fixed_offset_posix(3661, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<+010101>-1:01:01") == 0);
  CHECK(panel_clock::fixed_offset_posix(-3661, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<-010101>1:01:01") == 0);
  CHECK(panel_clock::fixed_offset_posix(61, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<+000101>-0:01:01") == 0);
  CHECK(panel_clock::fixed_offset_posix(-61, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<-000101>0:01:01") == 0);
  /* Half-hour zones, both signs. */
  CHECK(panel_clock::fixed_offset_posix(-19800, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<-0530>5:30") == 0);
  CHECK(panel_clock::fixed_offset_posix(34200, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<+0930>-9:30") == 0);
  /* The function refuses any buffer under 16 bytes outright,
   * and the result must fit with its NUL. "<-05>5" is 6 chars. */
  CHECK(!panel_clock::fixed_offset_posix(-18000, buf, 7));
  CHECK(!panel_clock::fixed_offset_posix(-18000, buf, 6));
  CHECK(panel_clock::fixed_offset_posix(-18000, buf, 16));
  CHECK(strcmp(buf, "<-05>5") == 0);
  CHECK(!panel_clock::fixed_offset_posix(3661, buf, 16));
  CHECK(panel_clock::fixed_offset_posix(3661, buf, 18));
  CHECK(strcmp(buf, "<+010101>-1:01:01") == 0);
  CHECK(!panel_clock::fixed_offset_posix(0, buf, 15));
  CHECK(!panel_clock::fixed_offset_posix(0, nullptr, 32));
  CHECK(!panel_clock::fixed_offset_posix(0, buf, 0));
}

/* ---- net_timer.h: boundaries, re-arm, millis() rollover ---- */

TEST(panel2_timer_boundaries_rearm_and_clear) {
  panel_net::Timer t;
  CHECK(!t.elapsed(0, 0));
  CHECK(!t.elapsed(UINT32_MAX, UINT32_MAX));
  t.start(100);
  CHECK(t.elapsed(100, 0));   /* a zero interval is already due */
  CHECK(!t.elapsed(100, 1));
  CHECK(t.elapsed(101, 1));
  CHECK(!t.elapsed(100 + 59999, 60000));
  CHECK(t.elapsed(100 + 60000, 60000));
  /* start() re-arms from the new stamp. */
  t.start(5000);
  CHECK(!t.elapsed(5000 + 59999, 60000));
  CHECK(t.elapsed(65000, 60000));
  /* clear() silences it until the next start(). */
  t.clear();
  CHECK(!t.elapsed(1000000, 1));
  /* The largest interval: due only once the full span passes. */
  t.start(0);
  CHECK(!t.elapsed(UINT32_MAX - 1, UINT32_MAX));
  CHECK(t.elapsed(UINT32_MAX, UINT32_MAX));
}

TEST(panel2_timer_retry_rollover_30min) {
  /* The 30-minute weather retry, started just before the
   * 49.7-day millis() rollover: due exactly one interval later,
   * not a millisecond early, across the wrap. */
  panel_net::Timer backoff;
  backoff.start(UINT32_MAX - 100);
  CHECK(!backoff.elapsed(1799898, 1800000));  /* 1 ms short */
  CHECK(backoff.elapsed(1799899, 1800000));   /* exactly due */
  /* The 60-second backoff across the same wrap. */
  panel_net::Timer retry;
  retry.start(UINT32_MAX - 1000);
  CHECK(!retry.elapsed(58998, 60000));
  CHECK(retry.elapsed(58999, 60000));
  /* A cleared timer never fires, even straddling the wrap. */
  retry.clear();
  CHECK(!retry.elapsed(59000, 60000));
}

/* ---- wifi_ssid.h: source and destination limits ---- */

TEST(panel2_ssid_copy_source_limits) {
  char dest[33];
  /* source_size bounds the scan, even mid-string. */
  const uint8_t src[] = {'a', 'b', 'c', 'd', 'e', 'f', '\0'};
  memset(dest, 'x', sizeof(dest));
  CHECK_EQ(panel_wifi::copy_ssid(dest, sizeof(dest), src, 3), 3);
  CHECK(strcmp(dest, "abc") == 0);
  /* An embedded NUL ends the SSID. */
  const uint8_t src2[] = {'a', 'b', '\0', 'c', 'd'};
  CHECK_EQ(panel_wifi::copy_ssid(dest, sizeof(dest), src2, sizeof(src2)), 2);
  CHECK(strcmp(dest, "ab") == 0);
  /* A zero-length source yields an empty string. */
  dest[0] = 'x';
  CHECK_EQ(panel_wifi::copy_ssid(dest, sizeof(dest), src, 0), 0);
  CHECK_EQ(dest[0], '\0');
  /* A source with no NUL at all copies exactly source_size. */
  uint8_t src3[8];
  memset(src3, 'x', sizeof(src3));
  CHECK_EQ(panel_wifi::copy_ssid(dest, sizeof(dest), src3, sizeof(src3)), 8);
  CHECK(memcmp(dest, src3, 8) == 0);
  CHECK_EQ(dest[8], '\0');
}

TEST(panel2_ssid_copy_destination_limits) {
  char dest[33];
  const uint8_t src[] = {'a', 'b', '\0'};
  /* One byte of room holds only the terminator. */
  dest[0] = 'x';
  CHECK_EQ(panel_wifi::copy_ssid(dest, 1, src, sizeof(src)), 0);
  CHECK_EQ(dest[0], '\0');
  CHECK_EQ(panel_wifi::copy_ssid(dest, 2, src, sizeof(src)), 1);
  CHECK(strcmp(dest, "a") == 0);
  /* A 32-byte SSID into a 32-byte destination keeps 31 chars. */
  uint8_t src32[32];
  memset(src32, 'x', sizeof(src32));
  char dest32[32];
  CHECK_EQ(panel_wifi::copy_ssid(dest32, sizeof(dest32), src32, sizeof(src32)), 31);
  CHECK_EQ(dest32[31], '\0');
  CHECK(memcmp(dest32, src32, 31) == 0);
  /* A long source clips to the destination, terminator included. */
  uint8_t src40[40];
  memset(src40, 'y', sizeof(src40));
  char dest10[10];
  CHECK_EQ(panel_wifi::copy_ssid(dest10, sizeof(dest10), src40, sizeof(src40)), 9);
  CHECK_EQ(dest10[9], '\0');
  CHECK(memcmp(dest10, src40, 9) == 0);
  /* Zero capacity touches nothing and reports zero. */
  dest[0] = 'x';
  CHECK_EQ(panel_wifi::copy_ssid(dest, 0, src, sizeof(src)), 0);
  CHECK_EQ(dest[0], 'x');
  CHECK_EQ(panel_wifi::copy_ssid(nullptr, 0, src, sizeof(src)), 0);
}

/* ---- weather_parse.h: forecast value bounds ---- */

TEST(panel2_forecast_value_bounds) {
  /* Temperature limits are inclusive on both ends. */
  const char *ok_bodies[] = {
      R"({"current":{"temperature_2m":-80,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":150,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":0},"daily":{"temperature_2m_max":[150],"temperature_2m_min":[-80]}})",
      R"({"current":{"temperature_2m":70,"weather_code":99},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[61]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2.0},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[61,62],"temperature_2m_min":[44,43]}})",
  };
  for (const char *body : ok_bodies) {
    panel_wx::Forecast data{};
    CHECK(panel_wx::forecast(body, std::strlen(body), data));
  }
  panel_wx::Forecast first{};
  CHECK(panel_wx::forecast(ok_bodies[5], std::strlen(ok_bodies[5]), first));
  CHECK_EQ(first.hi_f, 61);   /* only the first daily element is used */
  CHECK_EQ(first.lo_f, 44);

  /* Everything below is rejected, and a rejected body never
   * replaces the last good forecast. */
  const char *bad_bodies[] = {
      R"({"current":{"temperature_2m":-80.1,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":150.1,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":1e999,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":"54","weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":100},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":-1},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":"2"},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":["61"],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[150.1],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[-80.1]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2}})",
      R"({"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[],"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":61,"temperature_2m_min":[44]}})",
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[43],"temperature_2m_min":[44]}})",
  };
  panel_wx::Forecast data{50, 60, 40, 0, 0, false};
  for (const char *body : bad_bodies)
    CHECK(!panel_wx::forecast(body, std::strlen(body), data));
  CHECK_EQ(data.temp_f, 50);
  CHECK_EQ(data.hi_f, 60);
  CHECK_EQ(data.lo_f, 40);
  CHECK_EQ(data.code, 0);
}

TEST(panel2_forecast_utc_offset_rules) {
  /* A valid integral offset in range is kept; anything else
   * leaves has_utc_offset false while the forecast still loads. */
  const char *with_off =
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]},"utc_offset_seconds":%s})";
  char body[256];
  panel_wx::Forecast data{};
  std::snprintf(body, sizeof(body), with_off, "0");
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  CHECK(data.has_utc_offset);
  CHECK_EQ(data.utc_offset, 0);
  std::snprintf(body, sizeof(body), with_off, "-50400");
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  CHECK(data.has_utc_offset);
  CHECK_EQ(data.utc_offset, -50400);
  std::snprintf(body, sizeof(body), with_off, "50400");
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  CHECK(data.has_utc_offset);
  CHECK_EQ(data.utc_offset, 50400);
  for (const char *off : {"50401", "-50401", "3600.5", "\"3600\"", "null"}) {
    std::snprintf(body, sizeof(body), with_off, off);
    CHECK(panel_wx::forecast(body, std::strlen(body), data));
    CHECK(!data.has_utc_offset);
  }
  /* Absent entirely: same, no offset. */
  const char *no_off =
      R"({"current":{"temperature_2m":70,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})";
  CHECK(panel_wx::forecast(no_off, std::strlen(no_off), data));
  CHECK(!data.has_utc_offset);
}

/* ---- weather_parse.h: parser depth, quoting, framing ---- */

TEST(panel2_parse_depth_quoting_and_trailing) {
  /* good_prefix is the object WITHOUT its closing brace, so the
   * cases below can append one more field (or a second brace). */
  const char *good_prefix =
      R"({"current":{"temperature_2m":54,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]})";
  char body[1024];
  panel_wx::Forecast data{};
  /* Nesting depth 8 in an unused field is accepted... */
  std::snprintf(body, sizeof(body), "%s,\"other\":[[[[[[[]]]]]]]}",
                good_prefix);
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  /* ...depth 9 is refused outright (cJSON recursion bound). */
  std::snprintf(body, sizeof(body), "%s,\"other\":[[[[[[[[[]]]]]]]]]}",
                good_prefix);
  CHECK(!panel_wx::forecast(body, std::strlen(body), data));
  /* Braces and brackets inside a quoted string do not count. */
  std::snprintf(body, sizeof(body), "%s,\"note\":\"}{[\"}", good_prefix);
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  /* An escaped quote inside a string does not end it either. */
  std::snprintf(body, sizeof(body), "%s,\"note\":\"x\\\"}{y\"}", good_prefix);
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  /* Unbalanced input is refused both ways. */
  CHECK(!panel_wx::forecast(
      R"({"current":{"temperature_2m":54,"weather_code":2})",
      std::strlen(R"({"current":{"temperature_2m":54,"weather_code":2})"), data));
  std::snprintf(body, sizeof(body), "%s}}", good_prefix);
  CHECK(!panel_wx::forecast(body, std::strlen(body), data));
  /* Trailing whitespace is fine; trailing garbage is not. */
  std::snprintf(body, sizeof(body), "%s}  \n", good_prefix);
  CHECK(panel_wx::forecast(body, std::strlen(body), data));
  std::snprintf(body, sizeof(body), "%s} garbage", good_prefix);
  CHECK(!panel_wx::forecast(body, std::strlen(body), data));
  /* Not an object at all. */
  CHECK(!panel_wx::forecast("{}", 2, data));
  CHECK(!panel_wx::forecast("null", 4, data));
  CHECK(!panel_wx::forecast("[]", 2, data));
}

TEST(panel2_parse_rejects_embedded_nul_and_empty) {
  panel_wx::Forecast data{50, 60, 40, 0, 0, false};
  /* A NUL byte inside the claimed length: not a text body. */
  const char with_nul[] = {'{', '\0', '}'};
  CHECK(!panel_wx::forecast(with_nul, sizeof(with_nul), data));
  /* A length past the real terminator also trips the NUL scan. */
  CHECK(!panel_wx::forecast("{}", 5, data));
  CHECK(!panel_wx::forecast("", 0, data));
  const char *valid =
      R"({"current":{"temperature_2m":54,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})";
  CHECK(!panel_wx::forecast(valid, 0, data));
  CHECK_EQ(data.temp_f, 50);
  CHECK_EQ(data.hi_f, 60);
  CHECK_EQ(data.lo_f, 40);
  CHECK_EQ(data.code, 0);
  panel_wx::Place place{1, 2, "keep", "keep"};
  CHECK(!panel_wx::geocode(with_nul, sizeof(with_nul), place));
  CHECK_EQ(place.lat, 1);
  CHECK_EQ(place.lon, 2);
  CHECK(strcmp(place.name, "keep") == 0);
  CHECK(strcmp(place.tz, "keep") == 0);
}

/* ---- weather_parse.h: geocode fields, limits, truncation ---- */

TEST(panel2_geocode_fields_limits_and_truncation) {
  /* Coordinate limits are inclusive. */
  const char *edge_ok =
      R"({"results":[{"name":"P","longitude":180,"latitude":90}]})";
  panel_wx::Place p{};
  CHECK(panel_wx::geocode(edge_ok, std::strlen(edge_ok), p));
  CHECK_EQ(p.lat, 90);
  CHECK_EQ(p.lon, 180);
  const char *edge_ok2 =
      R"({"results":[{"name":"P","longitude":-180,"latitude":-90}]})";
  CHECK(panel_wx::geocode(edge_ok2, std::strlen(edge_ok2), p));
  CHECK_EQ(p.lat, -90);
  CHECK_EQ(p.lon, -180);

  /* Rejects leave the previous place untouched. */
  const char *bad[] = {
      R"({"results":[{"name":"P","longitude":180,"latitude":90.0001}]})",
      R"({"results":[{"name":"P","longitude":180.0001,"latitude":90}]})",
      R"({"results":[{"name":"P","longitude":"7","latitude":51}]})",
      R"({"results":[{"name":"","longitude":7,"latitude":51}]})",
      R"({"results":[{"longitude":7,"latitude":51}]})",
      R"({"results":[]})",
      R"({"results":{}})",
      R"({})",
  };
  panel_wx::Place keep{1, 2, "keep", "keep"};
  for (const char *body : bad)
    CHECK(!panel_wx::geocode(body, std::strlen(body), keep));
  CHECK_EQ(keep.lat, 1);
  CHECK_EQ(keep.lon, 2);
  CHECK(strcmp(keep.name, "keep") == 0);
  CHECK(strcmp(keep.tz, "keep") == 0);

  /* admin1 joins the name; a missing or empty admin1 does not. */
  const char *with_region =
      R"({"results":[{"name":"Staten Island","admin1":"New York","longitude":-74,"latitude":40.6}]})";
  CHECK(panel_wx::geocode(with_region, std::strlen(with_region), p));
  CHECK(strcmp(p.name, "Staten Island, New York") == 0);
  const char *no_region =
      R"({"results":[{"name":"Staten Island","longitude":-74,"latitude":40.6}]})";
  CHECK(panel_wx::geocode(no_region, std::strlen(no_region), p));
  CHECK(strcmp(p.name, "Staten Island") == 0);
  const char *empty_region =
      R"({"results":[{"name":"Staten Island","admin1":"","longitude":-74,"latitude":40.6}]})";
  CHECK(panel_wx::geocode(empty_region, std::strlen(empty_region), p));
  CHECK(strcmp(p.name, "Staten Island") == 0);

  /* The timezone rides along: 47 chars fit, 48 do not, and an
   * absent or empty timezone leaves it empty. */
  std::string tz47(47, 'Z'), tz48(48, 'Z');
  std::string body = "{\"results\":[{\"name\":\"P\",\"longitude\":7,\"latitude\":51,\"timezone\":\"" +
                     tz47 + "\"}]}";
  CHECK(panel_wx::geocode(body.c_str(), body.size(), p));
  CHECK_EQ(std::strlen(p.tz), 47);
  CHECK(strcmp(p.tz, tz47.c_str()) == 0);
  body = "{\"results\":[{\"name\":\"P\",\"longitude\":7,\"latitude\":51,\"timezone\":\"" +
         tz48 + "\"}]}";
  CHECK(panel_wx::geocode(body.c_str(), body.size(), p));
  CHECK_EQ(std::strlen(p.tz), 0);
  const char *no_tz =
      R"({"results":[{"name":"P","longitude":7,"latitude":51}]})";
  CHECK(panel_wx::geocode(no_tz, std::strlen(no_tz), p));
  CHECK_EQ(std::strlen(p.tz), 0);
  const char *empty_tz =
      R"({"results":[{"name":"P","longitude":7,"latitude":51,"timezone":""}]})";
  CHECK(panel_wx::geocode(empty_tz, std::strlen(empty_tz), p));
  CHECK_EQ(std::strlen(p.tz), 0);

  /* A long ASCII name truncates cleanly at the 47-char limit. */
  std::string a60(60, 'A');
  body = "{\"results\":[{\"name\":\"" + a60 +
         "\",\"admin1\":\"Region\",\"longitude\":7,\"latitude\":51}]}";
  CHECK(panel_wx::geocode(body.c_str(), body.size(), p));
  CHECK_EQ(std::strlen(p.name), 47);
  CHECK(strcmp(p.name, std::string(47, 'A').c_str()) == 0);
  /* A multibyte character cut at the byte limit is dropped
   * whole, so the name stays valid UTF-8. */
  std::string u24;
  for (int i = 0; i < 24; i++) u24 += "\xc3\xbc";  /* 24 x u-umlaut */
  body = "{\"results\":[{\"name\":\"" + u24 + "\",\"longitude\":7,\"latitude\":51}]}";
  CHECK(panel_wx::geocode(body.c_str(), body.size(), p));
  CHECK_EQ(std::strlen(p.name), 46);  /* 23 whole umlauts */
  CHECK((unsigned char)p.name[45] == 0xBC);
  CHECK(p.name[46] == '\0');
  /* A cut exactly on a character boundary keeps the last char. */
  std::string u23;
  for (int i = 0; i < 23; i++) u23 += "\xc3\xbc";
  body = "{\"results\":[{\"name\":\"" + u23 +
         "\",\"admin1\":\"X\",\"longitude\":7,\"latitude\":51}]}";
  CHECK(panel_wx::geocode(body.c_str(), body.size(), p));
  CHECK_EQ(std::strlen(p.name), 47);
  CHECK(p.name[46] == ',');
}
