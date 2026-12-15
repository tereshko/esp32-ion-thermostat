#pragma once

#include "../panel_ota_fakes/Arduino.h"

struct ResetSerial {
  void printf(const char *, ...) const {}
};
inline ResetSerial Serial;
