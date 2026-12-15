#pragma once

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
inline esp_err_t fake_nvs_erase_status = ESP_OK;
inline unsigned fake_nvs_erases, fake_nvs_inits;

inline esp_err_t nvs_flash_erase() {
  ++fake_nvs_erases;
  return fake_nvs_erase_status;
}
inline esp_err_t nvs_flash_init() {
  ++fake_nvs_inits;
  return ESP_OK;
}
inline const char *esp_err_to_name(esp_err_t) { return "test error"; }
