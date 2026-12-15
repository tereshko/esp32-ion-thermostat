#include <cstring>

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>

#include "framework.h"
#include "../panel-fw/src/ble_sensors.h"
#include "../panel-fw/src/net.h"

int g_wifi_state = WIFI_UI_IDLE;

namespace {
void tick(uint32_t now) {
  panel_test_now_ms = now;
  ble_loop(now);
}
}  // namespace

TEST(panel_ble_restores_room_and_refreshes_as_soon_as_wifi_is_free) {
  Preferences saved;
  CHECK(saved.begin("panel", false));
  const char mac[] = "A4:C1:38:05:9F:8D";
  CHECK_EQ(saved.putBytes("nur_mac", mac, sizeof(mac)), sizeof(mac));
  // Snapshot of the current room2 NVS format: six MAC bytes, then the name.
  uint8_t office[6 + BLE_ROOM_NAME_SIZE] = {0xA4, 0xC1, 0x38, 0x7E, 0x9D, 0xD2};
  std::memcpy(office + 6, "Office", sizeof("Office"));
  CHECK_EQ(saved.putBytes("room2", office, sizeof(office)), sizeof(office));
  saved.end();

  g_wifi_state = WIFI_UI_CONNECTING;
  panel_test_now_ms = 100;
  ble_init();
  CHECK(std::strcmp(ble_room_name(0), "Nursery") == 0);
  CHECK(std::strcmp(ble_room_name(2), "Office") == 0);
  auto &scan = *NimBLEDevice::getScan();
  tick(101);
  g_wifi_state = WIFI_UI_SCANNING;
  tick(199);
  CHECK_EQ(scan.start_calls, 0);

  // A refused background start must wait for the next refresh interval.
  g_wifi_state = WIFI_UI_CONNECTED;
  scan.accept_start = false;
  tick(200);
  CHECK_EQ(scan.start_calls, 1);
  CHECK(!scan.active);
  scan.accept_start = true;
  tick(201);
  tick(60199);
  CHECK_EQ(scan.start_calls, 1);
  tick(60200);
  CHECK_EQ(scan.start_calls, 2);
  CHECK(!scan.active);

  ble_request_scan();
  tick(60201);
  CHECK_EQ(scan.start_calls, 2);
  scan.finish();
  tick(60202);
  CHECK_EQ(scan.start_calls, 3);
  CHECK(scan.active);

  const NimBLEAdvertisedDevice room{{0x10, 0x16, 0x1A, 0x18,
      0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x8D, 0x00, 0xC8, 50, 92, 0x0B, 0xCC, 7}};
  scan.advertise(room);
  scan.finish();
  tick(60203);
  BleDiscovered results[BLE_DISCOVERED_MAX]{};
  CHECK_EQ(ble_search_results(results), 1);
  CHECK_EQ(ble_room_slot(results[0].mac), 0);
  float reading = 0;
  CHECK(ble_last_display_temp_c(0, &reading));
  CHECK(reading == 20.0f);

  CHECK(ble_clear(0));
  CHECK(ble_clear(2));
  tick(120202);
  CHECK_EQ(scan.start_calls, 3);
  CHECK(!ble_last_display_temp_c(0, &reading));
}
