#include "framework.h"
#include "../panel-fw/src/panel_pin.h"

TEST(panel_pin_boot_leaves_unconfigured_or_disabled_lock_without_a_code) {
  CHECK(!*panel_pin::restore(false, "", false, false, ""));
  CHECK(!*panel_pin::restore(false, "", false, true, "2468"));
  CHECK(!*panel_pin::restore(true, "off", true, true, "2468"));
  CHECK(!*panel_pin::restore(true, "5X35", true, true, "2468"));
}

TEST(panel_pin_boot_restores_current_and_previously_enabled_legacy_locks) {
  CHECK(std::strcmp(panel_pin::restore(true, "0042", false, false, ""), "0042") == 0);
  CHECK(std::strcmp(panel_pin::restore(false, "", true, true, "2468"), "2468") == 0);
  CHECK(std::strcmp(panel_pin::restore(false, "", true, false, ""), "1234") == 0);
  CHECK(!*panel_pin::restore(false, "", true, true, "246"));
}
