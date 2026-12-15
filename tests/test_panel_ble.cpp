#include <cmath>
#include <cstdint>
#include <cstring>

#include "framework.h"
#include "../panel-fw/src/ble_atc.h"

/* ATC1441 fixture for the Room 1 sensor (A4:C1:38:05:9F:8D):
 * 21.6 C, 50 %RH, 92 % battery, 3020 mV, counter 7. Temperature
 * is int16 BE / 10, exactly as ESPHome's atc_mithermometer
 * parses it. */
static const uint8_t kRoom1[] = {0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x8D,
                                 0x00, 0xD8, 0x32, 0x5C, 0x0B, 0xCC, 0x07};

TEST(panel_ble_atc_parses_room1_payload) {
  BleAtcReading r;
  CHECK(ble_atc_parse_service_data(kRoom1, sizeof(kRoom1), &r));
  uint8_t want_mac[6] = {0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x8D};
  CHECK(memcmp(r.mac, want_mac, 6) == 0);
  CHECK(fabsf(r.temp_c - 21.6f) < 0.01f);
  CHECK_EQ(r.humidity, 50);
  CHECK_EQ(r.battery_pct, 92);
  CHECK_EQ(r.battery_mv, 3020);
  CHECK_EQ(r.counter, 7);
}

TEST(panel_ble_atc_parses_negative_temperature) {
  uint8_t data[13];
  memcpy(data, kRoom1, sizeof(data));
  data[6] = 0xFF; /* -5 int16 BE = 0xFFFB -> -0.5 C */
  data[7] = 0xFB;
  BleAtcReading r;
  CHECK(ble_atc_parse_service_data(data, sizeof(data), &r));
  CHECK(fabsf(r.temp_c - (-0.5f)) < 0.01f);
}

TEST(panel_ble_atc_rejects_wrong_length) {
  BleAtcReading r;
  CHECK(!ble_atc_parse_service_data(kRoom1, 12, &r));
  CHECK(!ble_atc_parse_service_data(kRoom1, 14, &r));
  CHECK(!ble_atc_parse_service_data(nullptr, 13, &r));
}

TEST(panel_ble_atc_rejects_out_of_range_fields) {
  uint8_t data[13];
  BleAtcReading r;
  memcpy(data, kRoom1, sizeof(data));
  data[8] = 101; /* humidity > 100 */
  CHECK(!ble_atc_parse_service_data(data, sizeof(data), &r));
  memcpy(data, kRoom1, sizeof(data));
  data[9] = 101; /* battery > 100 */
  CHECK(!ble_atc_parse_service_data(data, sizeof(data), &r));
  memcpy(data, kRoom1, sizeof(data));
  data[6] = 0x03; /* 0x0300 = 768 -> 76.8 C, still in range */
  data[7] = 0x00;
  CHECK(ble_atc_parse_service_data(data, sizeof(data), &r));
  data[6] = 0x04; /* 0x0400 = 1024 -> 102.4 C */
  CHECK(!ble_atc_parse_service_data(data, sizeof(data), &r));
}

TEST(panel_ble_atc_finds_service_data_among_ad_structures) {
  /* flags (0x01) + service data (0x16, UUID 0x181A LE, 13-byte
   * ATC payload: length 0x10 = type + UUID + payload) + a
   * trailing TX-power block the parser must ignore. */
  uint8_t adv[] = {0x02, 0x01, 0x06, 0x10, 0x16, 0x1A, 0x18,
                   0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x8D, 0x00, 0xD8,
                   0x32, 0x5C, 0x0B, 0xCC, 0x07, 0x02, 0x0A, 0x00};
  BleAtcReading r;
  CHECK(ble_atc_parse_advertisement(adv, sizeof(adv), &r));
  CHECK(fabsf(r.temp_c - 21.6f) < 0.01f);
}

TEST(panel_ble_atc_accepts_room_temperature_that_old_parser_dropped) {
  // 0x0108 is 26.4 C on the wire. Swapping the bytes yields 204.9 C.
  constexpr uint8_t adv[] = {0x02, 0x01, 0x06, 0x10, 0x16, 0x1A, 0x18,
                             0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x8D, 0x01, 0x08,
                             39, 89, 0x0B, 0x62, 0x07};
  BleAtcReading r{};
  CHECK(ble_atc_parse_advertisement(adv, sizeof(adv), &r));
  CHECK(fabsf(r.temp_c - 26.4f) < 0.01f);
  CHECK_EQ(r.battery_mv, 2914);
}

TEST(panel_ble_atc_ignores_wrong_uuid_and_truncated_tail) {
  uint8_t wrong_uuid[] = {0x10, 0x16, 0x1A, 0x19, 0xA4, 0xC1, 0x38,
                          0x05, 0x9F, 0x8D, 0x00, 0xD8, 0x32, 0x5C,
                          0x0B, 0xCC, 0x07};
  BleAtcReading r;
  CHECK(!ble_atc_parse_advertisement(wrong_uuid, sizeof(wrong_uuid), &r));
  /* truncated: the length byte promises more than the buffer has */
  uint8_t truncated[] = {0x02, 0x01, 0x06, 0x0E, 0x16, 0x1A, 0x18, 0xA4};
  CHECK(!ble_atc_parse_advertisement(truncated, sizeof(truncated), &r));
  CHECK(!ble_atc_parse_advertisement(nullptr, 0, &r));
  CHECK(!ble_atc_parse_advertisement(kRoom1, sizeof(kRoom1), &r));
}

TEST(panel_ble_mac_format_and_parse_round_trip) {
  uint8_t mac[6] = {0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x8D};
  char buf[18];
  ble_mac_format(mac, buf, sizeof(buf));
  CHECK(strcmp(buf, "A4:C1:38:05:9F:8D") == 0);
  uint8_t back[6];
  CHECK(ble_mac_parse(buf, back));
  CHECK(memcmp(back, mac, 6) == 0);
  CHECK(ble_mac_parse("a4c138059f8d", back));
  CHECK(memcmp(back, mac, 6) == 0);
  CHECK(!ble_mac_parse("A4:C1:38:05:9F", back));
  CHECK(!ble_mac_parse("A4:C1:38:05:9F:8G", back));
  CHECK(!ble_mac_parse("", back));
  uint8_t zero[6] = {0};
  CHECK(ble_mac_is_zero(zero));
  CHECK(!ble_mac_is_zero(mac));
  CHECK(ble_mac_equal(mac, back));
}

TEST(panel_ble_reads_advertised_complete_name) {
  // An advertising packet seen together with its scan response.
  const uint8_t adv[] = {0x02, 0x01, 0x06, 0x04, 0x08, 'A', 'T', 'C',
                         0x0b, 0x09, 'A', 'T', 'C', '_', '0', '5', '9', 'F', '8', 'D'};
  char name[BLE_SENSOR_NAME_SIZE];
  ble_atc_read_name(adv, sizeof(adv), name);
  CHECK(strcmp(name, "ATC_059F8D") == 0);
  ble_atc_read_name(adv, sizeof(adv) - 1, name);
  CHECK(strcmp(name, "ATC") == 0);
  ble_atc_read_name(adv, 3, name);
  CHECK(name[0] == '\0');
}

TEST(panel_ble_passive_reading_keeps_sensor_name) {
  BleTable t;
  ble_table_init(&t);
  BleAtcReading reading;
  CHECK(ble_atc_parse_service_data(kRoom1, sizeof(kRoom1), &reading));
  strcpy(reading.name, "ATC_059F8D");
  ble_table_upsert(&t, &reading, -57, 1000);
  CHECK(ble_atc_parse_service_data(kRoom1, sizeof(kRoom1), &reading));
  ble_table_upsert(&t, &reading, -51, 2000);
  CHECK(strcmp(t.items[0].name, "ATC_059F8D") == 0);
  CHECK_EQ(t.items[0].last_seen_ms, 2000u);
}

TEST(panel_ble_table_upserts_and_sorts_by_rssi) {
  BleTable t;
  ble_table_init(&t);
  BleAtcReading a, b;
  CHECK(ble_atc_parse_service_data(kRoom1, sizeof(kRoom1), &a));
  uint8_t room2[] = {0xA4, 0xC1, 0x38, 0x7E, 0x9D, 0xD2,
                     0x00, 0xC2, 0x30, 0x57, 0x0B, 0xB8, 0x03};
  CHECK(ble_atc_parse_service_data(room2, sizeof(room2), &b));
  ble_table_upsert(&t, &a, -71, 1000);
  ble_table_upsert(&t, &b, -58, 1000);
  CHECK_EQ(t.count, 2);
  /* strongest first */
  CHECK(ble_mac_equal(t.items[0].mac, b.mac));
  /* refresh of the same MAC updates in place, no duplicate */
  ble_table_upsert(&t, &a, -50, 2000);
  CHECK_EQ(t.count, 2);
  CHECK(ble_mac_equal(t.items[0].mac, a.mac));
  CHECK_EQ(t.items[0].last_seen_ms, 2000u);
  const BleDiscovered *found = ble_table_find(&t, b.mac);
  CHECK(found != nullptr);
  CHECK(fabsf(found->temp_c - 19.4f) < 0.01f);
}

TEST(panel_ble_table_evicts_weakest_when_full) {
  BleTable t;
  ble_table_init(&t);
  for (int i = 0; i < BLE_DISCOVERED_MAX; i++) {
    BleAtcReading r;
    uint8_t data[13];
    memcpy(data, kRoom1, sizeof(data));
    data[5] = (uint8_t)i;
    CHECK(ble_atc_parse_service_data(data, sizeof(data), &r));
    ble_table_upsert(&t, &r, -50 - i, 1000);
  }
  CHECK_EQ(t.count, BLE_DISCOVERED_MAX);
  BleAtcReading near;
  uint8_t data[13];
  memcpy(data, kRoom1, sizeof(data));
  data[5] = 0xFF;
  CHECK(ble_atc_parse_service_data(data, sizeof(data), &near));
  ble_table_upsert(&t, &near, -40, 2000);
  CHECK_EQ(t.count, BLE_DISCOVERED_MAX);
  CHECK(ble_table_find(&t, near.mac) != nullptr);
  /* the weakest (-57) is gone */
  uint8_t weak[6] = {0xA4, 0xC1, 0x38, 0x05, 0x9F, 0x07};
  CHECK(ble_table_find(&t, weak) == nullptr);
}

TEST(panel_ble_table_prunes_stale_entries) {
  BleTable t;
  ble_table_init(&t);
  BleAtcReading a;
  CHECK(ble_atc_parse_service_data(kRoom1, sizeof(kRoom1), &a));
  ble_table_upsert(&t, &a, -60, 1000);
  ble_table_prune(&t, 1000 + BLE_DISCOVERED_STALE_MS);
  CHECK_EQ(t.count, 1);
  ble_table_prune(&t, 1000 + BLE_DISCOVERED_STALE_MS + 1);
  CHECK_EQ(t.count, 0);
}
