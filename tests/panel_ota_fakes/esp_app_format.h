#pragma once

#include <cstdint>

constexpr uint8_t ESP_IMAGE_HEADER_MAGIC = 0xe9;
constexpr uint16_t ESP_CHIP_ID_ESP32S3 = 9;

struct esp_image_header_t {
  uint8_t magic;
  uint8_t before_chip_id[11];
  uint16_t chip_id;
  uint8_t after_chip_id[10];
};
struct esp_image_segment_header_t { uint32_t load_addr, data_len; };
