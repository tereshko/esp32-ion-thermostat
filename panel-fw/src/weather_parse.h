#pragma once

#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace panel_wx {

struct Place {
  double lat, lon;
  char name[48];
};

struct Forecast {
  double temp_f, hi_f, lo_f;
  int code;
};

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

inline Json parse(const char *body, size_t length) {
  Json doc(nullptr, cJSON_Delete);
  if (!length || std::memchr(body, '\0', length)) return doc;

  // The queried response is shallow; bound cJSON's recursion before parsing.
  int depth = 0;
  bool quoted = false, escaped = false;
  for (size_t i = 0; i < length; ++i) {
    char ch = body[i];
    if (quoted) {
      if (escaped) escaped = false;
      else if (ch == '\\') escaped = true;
      else if (ch == '"') quoted = false;
    } else if (ch == '"') {
      quoted = true;
    } else if (ch == '{' || ch == '[') {
      if (++depth > 8) return doc;
    } else if (ch == '}' || ch == ']') {
      if (--depth < 0) return doc;
    }
  }
  if (depth == 0 && !quoted)
    doc.reset(cJSON_ParseWithLengthOpts(body, length + 1, nullptr, true));
  return doc;
}

inline const cJSON *field(const cJSON *obj, const char *key) {
  return cJSON_IsObject(obj) ? cJSON_GetObjectItemCaseSensitive(obj, key) : nullptr;
}

inline const cJSON *first(const cJSON *arr) {
  return cJSON_IsArray(arr) ? cJSON_GetArrayItem(arr, 0) : nullptr;
}

inline bool number(const cJSON *node, double &out) {
  if (!cJSON_IsNumber(node) || !std::isfinite(node->valuedouble)) return false;
  out = node->valuedouble;
  return true;
}

inline bool geocode(const char *body, size_t length, Place &out) {
  auto doc = parse(body, length);
  const cJSON *result = first(field(doc.get(), "results"));
  const cJSON *name = field(result, "name");
  const cJSON *region = field(result, "admin1");
  Place place{};
  if (!number(field(result, "latitude"), place.lat) || std::fabs(place.lat) > 90.0 ||
      !number(field(result, "longitude"), place.lon) || std::fabs(place.lon) > 180.0 ||
      !cJSON_IsString(name) || !name->valuestring[0])
    return false;
  if (cJSON_IsString(region) && region->valuestring[0])
    std::snprintf(place.name, sizeof(place.name), "%s, %s", name->valuestring, region->valuestring);
  else
    std::snprintf(place.name, sizeof(place.name), "%s", name->valuestring);
  size_t end = std::strlen(place.name);
  if (end == sizeof(place.name) - 1) {
    // Drop a multibyte character only if it was cut at the byte limit.
    size_t start = end - 1;
    while (start > 0 && (static_cast<unsigned char>(place.name[start]) & 0xC0) == 0x80)
      --start;
    unsigned char lead = place.name[start];
    size_t width = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    if (width > end - start) place.name[start] = '\0';
  }
  out = place;
  return true;
}

inline bool forecast(const char *body, size_t length, Forecast &out) {
  auto doc = parse(body, length);
  const cJSON *current = field(doc.get(), "current");
  const cJSON *daily = field(doc.get(), "daily");
  Forecast data{};
  double code;
  auto temp = [](const cJSON *node, double &v) { return number(node, v) && v >= -80 && v <= 150; };
  if (!temp(field(current, "temperature_2m"), data.temp_f) ||
      !temp(first(field(daily, "temperature_2m_max")), data.hi_f) ||
      !temp(first(field(daily, "temperature_2m_min")), data.lo_f) ||
      data.lo_f > data.hi_f ||
      !number(field(current, "weather_code"), code) || code < 0 || code > 99 || code != std::floor(code))
    return false;
  data.code = static_cast<int>(code);
  out = data;
  return true;
}

}  // namespace panel_wx
