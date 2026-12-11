#include "framework.h"
#include "../panel-fw/src/weather_parse.h"

TEST(panel_forecast_uses_only_the_current_and_daily_sections) {
  const char body[] = R"({
    "daily": { "temperature_2m_max": [61], "temperature_2m_min": [44] },
    "temperature_2m": -42,
    "current" : { "weather_code": 2, "temperature_2m": 54.5 }
  })";
  panel_wx::Forecast data{};
  CHECK(panel_wx::forecast(body, sizeof(body) - 1, data));
  CHECK_EQ(data.temp_f, 54.5);
  CHECK_EQ(data.code, 2);
  CHECK_EQ(data.hi_f, 61);
  CHECK_EQ(data.lo_f, 44);
}

TEST(panel_forecast_rejects_bad_body_without_replacing_last_good_result) {
  const char *bodies[] = {
    R"({"current":{"temperature_2m":54,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]})",
    R"({"current":{},"hourly":{"temperature_2m":54,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
    R"({"current":{"temperature_2m":null,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
    R"({"current":{"temperature_2m":54,"weather_code":2},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}}x)",
    R"({"current":{"temperature_2m":54,"weather_code":2.5},"daily":{"temperature_2m_max":[61],"temperature_2m_min":[44]}})",
    R"({"current":{"temperature_2m":54,"weather_code":2},"daily":{"temperature_2m_max":[44],"temperature_2m_min":[61]}})",
  };
  panel_wx::Forecast data{50, 60, 40, 0};
  for (const char *body : bodies)
    CHECK(!panel_wx::forecast(body, std::strlen(body), data));
  CHECK_EQ(data.temp_f, 50);
  CHECK_EQ(data.code, 0);
}

TEST(panel_geocode_decodes_the_first_results_name_and_checks_coordinates) {
  const char body[] = R"({"name":"Wrong","results":[
    {"name":"M\u00fcnster","admin1":"Region","longitude":7,"latitude":51},
    {"name":"Other","longitude":8,"latitude":52}
  ]})";
  const char invalid[] = R"({"results":[{"name":"Nowhere","longitude":181,"latitude":51}]})";
  panel_wx::Place data{};
  CHECK(panel_wx::geocode(body, sizeof(body) - 1, data));
  CHECK(std::strcmp(data.name, "M\xc3\xbcnster, Region") == 0);
  CHECK_EQ(data.lat, 51);
  CHECK_EQ(data.lon, 7);
  CHECK(!panel_wx::geocode(invalid, sizeof(invalid) - 1, data));
}

TEST(panel_geocode_rejects_excessive_depth_even_in_unused_fields) {
  const char body[] = R"({"results":[{"name":"Place","longitude":7,"latitude":51}],
    "other":[[[[[[[[[]]]]]]]]]})";
  panel_wx::Place data{};
  CHECK(!panel_wx::geocode(body, sizeof(body) - 1, data));
}
