#pragma once

#include <cstring>

namespace panel_pin {

inline constexpr char kKey[] = "lock_code";
inline constexpr char kDisabled[] = "off";

inline bool valid(const char *code) {
  return code && std::strlen(code) == 4 && std::strspn(code, "0123456789") == 4;
}

// An explicit new record always wins. Only a previously enabled
// build 41 lock can inherit that firmware's implicit PIN.
inline const char *restore(bool has_record, const char *record, bool legacy_enabled,
                           bool legacy_has_code, const char *legacy_code) {
  if (has_record) return valid(record) ? record : "";
  if (!legacy_enabled) return "";
  if (!legacy_has_code) return "1234";
  return valid(legacy_code) ? legacy_code : "";
}

}  // namespace panel_pin
