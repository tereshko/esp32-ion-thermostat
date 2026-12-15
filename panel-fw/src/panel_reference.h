#pragma once

#include <math.h>
#include "ble_sensors.h"

namespace panel_reference {

constexpr int kWall = 2;
constexpr int kAverage = 3;

inline int room_source(int slot) { return slot < kWall ? slot : slot + 2; }

struct Readings {
  float wall = NAN;
  float rooms[BLE_SLOT_COUNT];
  const char *names[BLE_SLOT_COUNT]{};

  Readings() {
    for (auto &temperature : rooms) temperature = NAN;
  }

  struct Average {
    float temperature;
    int count;
  };

  Average average() const {
    float sum = 0;
    int count = 0;
    auto include = [&](float temperature) {
      if (!isfinite(temperature)) return;
      sum += temperature;
      ++count;
    };
    include(wall);
    for (float temperature : rooms) include(temperature);
    return {count ? sum / count : NAN, count};
  }

  struct Display {
    float temperature;
    const char *room_name;
    int source;
  };

  Display display(int source) const {
    for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot)
      if (source == room_source(slot) && names[slot])
        return {rooms[slot], names[slot], source};
    if (source == kWall && isfinite(wall)) return {wall, "", kWall};
    return {average().temperature, "", kAverage};
  }
};

}  // namespace panel_reference
