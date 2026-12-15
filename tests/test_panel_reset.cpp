#include <Arduino.h>
#include <nvs_flash.h>

#include "framework.h"
#include "../panel-fw/src/panel_reset.h"

TEST(panel_reset_restarts_only_after_erasing_default_nvs) {
  fake_nvs_erase_status = 1;
  CHECK(!panel_factory_reset());
  CHECK_EQ(fake_nvs_erases, 1);
  CHECK_EQ(fake_nvs_inits, 1);
  CHECK_EQ(ESP.restarts, 0);

  fake_nvs_erase_status = ESP_OK;
  CHECK(panel_factory_reset());
  CHECK_EQ(fake_nvs_erases, 2);
  CHECK_EQ(fake_nvs_inits, 1);
  CHECK_EQ(ESP.restarts, 1);
}
