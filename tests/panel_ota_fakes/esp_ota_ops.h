#pragma once

#include <cstddef>

struct esp_partition_t { size_t size; };
inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) {
  static const esp_partition_t slot{6553600};
  return &slot;
}
