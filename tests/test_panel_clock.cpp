#include <cstring>

#include "framework.h"
#include "../panel-fw/src/clock_fmt.h"

using panel_clock::ClockText;

TEST(panel_clock_format_12h_edges) {
  ClockText t;
  CHECK(panel_clock::format(0, 0, true, t));
  CHECK(strcmp(t.hm, "12:00") == 0);
  CHECK(strcmp(t.ampm, "AM") == 0);
  CHECK(panel_clock::format(12, 0, true, t));
  CHECK(strcmp(t.hm, "12:00") == 0);
  CHECK(strcmp(t.ampm, "PM") == 0);
  CHECK(panel_clock::format(11, 59, true, t));
  CHECK(strcmp(t.hm, "11:59") == 0);
  CHECK(strcmp(t.ampm, "AM") == 0);
  CHECK(panel_clock::format(13, 5, true, t));
  CHECK(strcmp(t.hm, "1:05") == 0);
  CHECK(strcmp(t.ampm, "PM") == 0);
  CHECK(panel_clock::format(23, 59, true, t));
  CHECK(strcmp(t.hm, "11:59") == 0);
  CHECK(strcmp(t.ampm, "PM") == 0);
  CHECK(panel_clock::format(7, 5, true, t));
  CHECK(strcmp(t.hm, "7:05") == 0);
}

TEST(panel_clock_format_24h_zero_padded_no_ampm) {
  ClockText t;
  CHECK(panel_clock::format(0, 0, false, t));
  CHECK(strcmp(t.hm, "00:00") == 0);
  CHECK(t.ampm[0] == '\0');
  CHECK(panel_clock::format(7, 5, false, t));
  CHECK(strcmp(t.hm, "07:05") == 0);
  CHECK(panel_clock::format(19, 5, false, t));
  CHECK(strcmp(t.hm, "19:05") == 0);
  CHECK(panel_clock::format(23, 59, false, t));
  CHECK(strcmp(t.hm, "23:59") == 0);
}

TEST(panel_clock_format_rejects_out_of_range) {
  ClockText t;
  strcpy(t.hm, "keep");
  CHECK(!panel_clock::format(-1, 0, true, t));
  CHECK(!panel_clock::format(24, 0, true, t));
  CHECK(!panel_clock::format(12, -1, false, t));
  CHECK(!panel_clock::format(12, 60, false, t));
  CHECK(strcmp(t.hm, "keep") == 0);
}

TEST(panel_clock_hour12_24_roundtrip_all_hours) {
  for (int h = 0; h < 24; h++) {
    bool pm;
    int h12 = panel_clock::hour12_from_24(h, pm);
    CHECK(h12 >= 1 && h12 <= 12);
    CHECK_EQ(panel_clock::hour24_from_12(h12, pm), h);
  }
  CHECK_EQ(panel_clock::hour24_from_12(12, false), 0);
  CHECK_EQ(panel_clock::hour24_from_12(12, true), 12);
}

TEST(panel_clock_manual_step_wraps) {
  CHECK_EQ(panel_clock::step_hour24(23, 1), 0);
  CHECK_EQ(panel_clock::step_hour24(0, -1), 23);
  CHECK_EQ(panel_clock::step_hour24(12, 1), 13);
  CHECK_EQ(panel_clock::step_minute(59, 1), 0);
  CHECK_EQ(panel_clock::step_minute(0, -1), 59);
  CHECK_EQ(panel_clock::step_minute(30, 1), 31);
}

TEST(panel_clock_iana_table_us_zones) {
  CHECK(strcmp(panel_clock::posix_tz_for_iana("America/New_York"),
               "EST5EDT,M3.2.0,M11.1.0") == 0);
  CHECK(strcmp(panel_clock::posix_tz_for_iana("America/Chicago"),
               "CST6CDT,M3.2.0,M11.1.0") == 0);
  CHECK(strcmp(panel_clock::posix_tz_for_iana("America/Denver"),
               "MST7MDT,M3.2.0,M11.1.0") == 0);
  CHECK(strcmp(panel_clock::posix_tz_for_iana("America/Phoenix"), "MST7") == 0);
  CHECK(strcmp(panel_clock::posix_tz_for_iana("America/Los_Angeles"),
               "PST8PDT,M3.2.0,M11.1.0") == 0);
  CHECK(strcmp(panel_clock::posix_tz_for_iana("America/Anchorage"),
               "AKST9AKDT,M3.2.0,M11.1.0") == 0);
  CHECK(strcmp(panel_clock::posix_tz_for_iana("Pacific/Honolulu"), "HST10") == 0);
  CHECK(panel_clock::posix_tz_for_iana("America/Nowhere") == nullptr);
  CHECK(panel_clock::posix_tz_for_iana("") == nullptr);
  CHECK(panel_clock::posix_tz_for_iana(nullptr) == nullptr);
}

TEST(panel_clock_fixed_offset_posix_sign_inverted) {
  char buf[32];
  CHECK(panel_clock::fixed_offset_posix(-5L * 3600, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<-05>5") == 0);
  CHECK(panel_clock::fixed_offset_posix(19800, buf, sizeof(buf)));  /* UTC+5:30 */
  CHECK(strcmp(buf, "<+0530>-5:30") == 0);
  CHECK(panel_clock::fixed_offset_posix(0, buf, sizeof(buf)));
  CHECK(strcmp(buf, "<+00>0") == 0);
  CHECK(panel_clock::fixed_offset_posix(-12600, buf, sizeof(buf)));  /* UTC-3:30 */
  CHECK(strcmp(buf, "<-0330>3:30") == 0);
  CHECK(!panel_clock::fixed_offset_posix(15L * 3600, buf, sizeof(buf)));
  CHECK(!panel_clock::fixed_offset_posix(-15L * 3600, buf, sizeof(buf)));
  CHECK(!panel_clock::fixed_offset_posix(0, buf, 8));
}
