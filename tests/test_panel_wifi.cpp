#include <cstdint>
#include <cstring>

#include "framework.h"
#include "../panel-fw/src/net_timer.h"
#include "../panel-fw/src/wifi_ssid.h"

TEST(panel_wifi_ssid_copy_keeps_full_length_ssid_terminated) {
  uint8_t source[32];
  memset(source, 'x', sizeof(source));
  char destination[33];

  CHECK_EQ(panel_wifi::copy_ssid(destination, sizeof(destination), source, sizeof(source)), 32);
  CHECK(memcmp(destination, source, sizeof(source)) == 0);
  CHECK_EQ(destination[32], '\0');
}

TEST(panel_wifi_ssid_copy_truncates_to_destination_capacity) {
  const uint8_t source[] = {'n', 'e', 't', 'w', 'o', 'r', 'k', '\0'};
  char destination[5];

  CHECK_EQ(panel_wifi::copy_ssid(destination, sizeof(destination), source, sizeof(source)), 4);
  CHECK(strcmp(destination, "netw") == 0);
}

TEST(panel_wifi_ssid_copy_handles_empty_and_zero_capacity) {
  const uint8_t source[] = {'\0', 'x'};
  char destination[1] = {'x'};

  CHECK_EQ(panel_wifi::copy_ssid(destination, sizeof(destination), source, sizeof(source)), 0);
  CHECK_EQ(destination[0], '\0');
  CHECK_EQ(panel_wifi::copy_ssid(destination, 0, source, sizeof(source)), 0);
}

TEST(panel_connection_timeout_crosses_millis_rollover) {
  panel_net::Timer timer;
  const uint32_t start = UINT32_MAX - 1000;
  timer.start(start);

  CHECK(!timer.elapsed(start + 14999, 15000));
  CHECK(timer.elapsed(start + 15000, 15000));
}

TEST(panel_weather_backoff_is_not_active_on_long_uptime) {
  panel_net::Timer backoff;
  CHECK(!backoff.elapsed(0x80000000u, 60000));

  backoff.start(UINT32_MAX - 100);
  CHECK(!backoff.elapsed(59898, 60000));
  CHECK(backoff.elapsed(59899, 60000));
  backoff.clear();
  CHECK(!backoff.elapsed(0x80000000u, 60000));
}
