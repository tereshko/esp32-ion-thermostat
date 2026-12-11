#include <cstring>

#include "framework.h"
#include "../panel-fw/src/temp_units.h"

using namespace panel_temp;

TEST(panel_units_conversion_known_points) {
  CHECK(f_to_c(32.0) == 0.0);
  CHECK(f_to_c(212.0) == 100.0);
  CHECK(c_to_f(0.0) == 32.0);
  CHECK(c_to_f(100.0) == 212.0);
  CHECK_EQ(c_half_tenths_from_f(70), 210);   /* 21.1 C -> 21.0 grid */
  CHECK_EQ(c_half_tenths_from_f(71), 215);   /* 21.7 C -> 21.5 grid */
  CHECK_EQ(c_half_tenths_from_f(72), 220);   /* 22.2 C -> 22.0 grid */
  CHECK_EQ(f_from_c_half_tenths(215), 71);
  CHECK_EQ(f_from_c_half_tenths(100), 50);   /* heat floor */
  CHECK_EQ(f_from_c_half_tenths(295), 85);   /* heat ceiling */
  CHECK_EQ(f_from_c_half_tenths(370), 99);   /* cool ceiling */
}

TEST(panel_units_fahrenheit_step_is_one_degree) {
  CHECK_EQ(step_f(70, 1, 50, 85, false), 71);
  CHECK_EQ(step_f(70, -1, 50, 85, false), 69);
  CHECK_EQ(step_f(85, 1, 50, 85, false), 85);
  CHECK_EQ(step_f(50, -1, 50, 99, false), 50);
}

TEST(panel_units_celsius_step_half_degree_grid) {
  /* On-grid values step exactly one half degree C. */
  CHECK_EQ(step_f(70, 1, 50, 85, true), 71);   /* 21.0 -> 21.5 */
  CHECK_EQ(step_f(71, 1, 50, 85, true), 72);   /* 21.5 -> 22.0 */
  CHECK_EQ(step_f(72, 1, 50, 85, true), 73);   /* 22.0 -> 22.5 */
  CHECK_EQ(step_f(73, -1, 50, 85, true), 72);
  CHECK_EQ(step_f(50, 1, 50, 85, true), 51);   /* 10.0 -> 10.5 */
  CHECK_EQ(step_f(85, -1, 50, 85, true), 84);  /* 29.5 -> 29.0 */
  CHECK_EQ(step_f(85, 1, 50, 85, true), 85);   /* ceiling holds */
  CHECK_EQ(step_f(99, 1, 50, 99, true), 99);
  CHECK_EQ(step_f(50, -1, 50, 99, true), 50);
}

TEST(panel_units_celsius_step_roundtrip_no_drift) {
  /* Every stored value in the setpoint range: + then - and
   * - then + return to the exact start (away from the rails),
   * and a long up/down walk ends where it began. */
  for (int f = 51; f < 99; f++) {
    int up = step_f(f, 1, 50, 99, true);
    CHECK(up > f);
    CHECK_EQ(step_f(up, -1, 50, 99, true), f);
    int down = step_f(f, -1, 50, 99, true);
    CHECK(down < f);
    CHECK_EQ(step_f(down, 1, 50, 99, true), f);
  }
  int v = 70;
  for (int i = 0; i < 20; i++) v = step_f(v, 1, 50, 99, true);
  for (int i = 0; i < 20; i++) v = step_f(v, -1, 50, 99, true);
  CHECK_EQ(v, 70);
}

TEST(panel_units_format_setpoint) {
  char b[16];
  format_setpoint_f(b, sizeof(b), 70, false, true);
  CHECK(strcmp(b, "70°") == 0);
  format_setpoint_f(b, sizeof(b), 70, false, false);
  CHECK(strcmp(b, "70") == 0);
  format_setpoint_f(b, sizeof(b), 70, true, true);
  CHECK(strcmp(b, "21°") == 0);              /* trailing .0 trimmed */
  format_setpoint_f(b, sizeof(b), 71, true, true);
  CHECK(strcmp(b, "21.5°") == 0);
  format_setpoint_f(b, sizeof(b), 71, true, false);
  CHECK(strcmp(b, "21.5") == 0);
  format_setpoint_f(b, sizeof(b), 50, true, true);
  CHECK(strcmp(b, "10°") == 0);
  format_setpoint_f(b, sizeof(b), 99, true, true);
  CHECK(strcmp(b, "37°") == 0);
}

TEST(panel_units_format_measured) {
  char b[16];
  format_measured_f(b, sizeof(b), 72.0, false, 0, true);
  CHECK(strcmp(b, "72°") == 0);
  format_measured_f(b, sizeof(b), 72.0, true, 1, true);
  CHECK(strcmp(b, "22.2°") == 0);
  format_measured_c(b, sizeof(b), 22.25, true, 1, false);
  CHECK(strcmp(b, "22.2") == 0 || strcmp(b, "22.3") == 0);
  format_measured_c(b, sizeof(b), 20.0, false, 1, true);
  CHECK(strcmp(b, "68.0°") == 0);
}
