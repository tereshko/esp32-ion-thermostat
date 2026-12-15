#include "panel_reset.h"

#include <Arduino.h>
#include <nvs_flash.h>

bool panel_factory_reset(void) {
  // Every panel setting is in the default NVS partition. This also
  // clears legacy keys without touching firmware or the OTA selector.
  const esp_err_t status = nvs_flash_erase();
  if (status != ESP_OK) {
    Serial.printf("[panel-fw] Factory reset failed: %s\n", esp_err_to_name(status));
    nvs_flash_init();
    return false;
  }
  ESP.restart();
  return true;
}
