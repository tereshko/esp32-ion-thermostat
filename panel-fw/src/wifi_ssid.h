#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace panel_wifi {

inline size_t copy_ssid(char *destination, size_t destination_size,
                        const uint8_t *source, size_t source_size) {
  if (destination_size == 0) return 0;

  size_t length = 0;
  while (length < source_size && length + 1 < destination_size && source[length] != 0)
    length++;
  if (length) memcpy(destination, source, length);
  destination[length] = '\0';
  return length;
}

}  // namespace panel_wifi
