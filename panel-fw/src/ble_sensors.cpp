/* BLE room sensors — device implementation (Arduino + NimBLE).
 *
 * The NimBLE host task stages advertisements and scan diagnostics.
 * The Arduino loop consumes them and owns the discovery table and UI state.
 *
 * Radio discipline: a scan starts only when no Wi-Fi scan or
 * connect is in flight (g_wifi_state). ble_request_scan() from
 * the UI only raises a pending flag; ble_loop() starts the scan
 * when the radio allows. A scan already running coalesces.
 * Background refresh scans run only while at least one slot
 * has a sensor picked. The first refresh starts as soon as the
 * radio is available, followed by a 60 s refresh cadence.
 */
#include "ble_sensors.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>

#include "net.h"

uint32_t g_ble_gen = 0;

namespace {

constexpr uint32_t kScanMs = 12000;      /* one picker scan */
constexpr uint32_t kRefreshMs = 60000;  /* background refresh cadence */
constexpr int kStagingMax = BLE_DISCOVERED_MAX;

Preferences s_prefs;
BleTable s_table;
struct ScanUpdates {
  BleDiscovered readings[kStagingMax];
  int count;
  unsigned advertisements;
  unsigned valid_packets;
  bool ended;
  int reason;
};

portMUX_TYPE s_scan_lock = portMUX_INITIALIZER_UNLOCKED;
ScanUpdates s_updates{};

struct RoomSensor {
  uint8_t mac[6];
  char name[BLE_ROOM_NAME_SIZE];
};
RoomSensor s_rooms[BLE_SLOT_COUNT]{};
// RAM only. Do not write flash on every advertisement.
struct DisplayReading { float temp_c; bool valid; };
DisplayReading s_last[BLE_SLOT_COUNT]{};
constexpr const char *kOldMacKeys[] = {"nur_mac", "bed_mac"};
constexpr const char *kOldRoomNames[] = {"Nursery", "Bedroom"};

void room_key(int slot, char (&key)[8]) {
  snprintf(key, sizeof(key), "room%d", slot);
}

bool s_ble_ready = false;
bool s_scanning = false;
bool s_scan_pending = false;
bool s_search_failed = false;
bool s_search_started = false;
uint32_t s_search_start_ms = 0;
uint32_t s_last_scan_start_ms = 0;
uint32_t s_last_refresh_ms = 0;

bool wifi_radio_free(void) {
  return g_wifi_state != WIFI_UI_SCANNING && g_wifi_state != WIFI_UI_CONNECTING;
}

bool save_room(int slot, const RoomSensor &room) {
  char key[8];
  room_key(slot, key);
  if (!s_prefs.begin("panel", false)) return false;
  bool saved = s_prefs.putBytes(key, &room, sizeof(room)) == sizeof(room);
  s_prefs.end();
  if (!saved) return false;
  if (!ble_mac_equal(s_rooms[slot].mac, room.mac)) {
    s_last[slot] = {};
    if (!ble_mac_is_zero(room.mac)) {
      const auto *d = ble_table_find(&s_table, room.mac);
      if (d) s_last[slot] = {d->temp_c, true};
    }
  }
  s_rooms[slot] = room;
  ++g_ble_gen;
  return true;
}

/* NimBLE-Arduino 2.6.0 API: callbacks receive a pointer, the
 * scan is started with a millisecond duration and returns at
 * once (completion lands in onScanEnd), and the raw payload is
 * a byte vector. */
class BleScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *dev) override {
    if (!dev) return;
    BleAtcReading reading;
    const auto &payload = dev->getPayload();
    bool valid = ble_atc_parse_advertisement(payload.data(), payload.size(), &reading);
    if (valid) ble_atc_read_name(payload.data(), payload.size(), reading.name);
    uint32_t now_ms = millis();
    int rssi = dev->getRSSI();

    portENTER_CRITICAL(&s_scan_lock);
    ++s_updates.advertisements;
    if (valid) {
      ++s_updates.valid_packets;
      int i = 0;
      while (i < s_updates.count &&
             !ble_mac_equal(s_updates.readings[i].mac, reading.mac)) ++i;
      if (i < kStagingMax) {
        BleDiscovered &item = s_updates.readings[i];
        memcpy(item.mac, reading.mac, sizeof(item.mac));
        item.temp_c = reading.temp_c;
        item.humidity = reading.humidity;
        item.battery_pct = reading.battery_pct;
        item.rssi = rssi;
        item.last_seen_ms = now_ms;
        if (i == s_updates.count) {
          item.name[0] = '\0';
          ++s_updates.count;
        }
        if (reading.name[0]) memcpy(item.name, reading.name, sizeof(item.name));
      }
    }
    portEXIT_CRITICAL(&s_scan_lock);
  }
  void onScanEnd(const NimBLEScanResults &, int reason) override {
    portENTER_CRITICAL(&s_scan_lock);
    s_updates.ended = true;
    s_updates.reason = reason;
    portEXIT_CRITICAL(&s_scan_lock);
  }
};

BleScanCallbacks s_callbacks;

bool start_scan(uint32_t now_ms, bool discover_names) {
  if (!s_ble_ready || s_scanning) return false;
  NimBLEScan *scan = NimBLEDevice::getScan();
  if (!scan) return false;
  portENTER_CRITICAL(&s_scan_lock);
  s_updates.count = 0;
  s_updates.advertisements = 0;
  s_updates.valid_packets = 0;
  s_updates.ended = false;
  portEXIT_CRITICAL(&s_scan_lock);
  /* duration is milliseconds; start() returns at once, the
   * end lands in onScanEnd — the loop never blocks on BLE. */
  scan->setActiveScan(discover_names);
  if (!scan->start(kScanMs, false, true)) {
    Serial.printf("[ble] scan start refused\n");
    return false;
  }
  s_scanning = true;
  s_last_scan_start_ms = now_ms;
  s_last_refresh_ms = now_ms;
  Serial.printf("[ble] scan started\n");
  return true;
}

} /* namespace */

void ble_init(void) {
  ble_table_init(&s_table);
  if (s_prefs.begin("panel", true)) {
    for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot) {
      char key[8];
      room_key(slot, key);
      if (s_prefs.isKey(key)) {
        RoomSensor room{};
        if (s_prefs.getBytesLength(key) == sizeof(room) &&
            s_prefs.getBytes(key, &room, sizeof(room)) == sizeof(room)) {
          room.name[sizeof(room.name) - 1] = '\0';
          s_rooms[slot] = room;
        }
      } else if (slot < 2) {
        char mac[18] = "";
        s_prefs.getString(kOldMacKeys[slot], mac, sizeof(mac));
        RoomSensor room{};
        if (ble_mac_parse(mac, room.mac) && !ble_mac_is_zero(room.mac)) {
          snprintf(room.name, sizeof(room.name), "%s", kOldRoomNames[slot]);
          s_rooms[slot] = room;
        }
      }
    }
    s_prefs.end();
  } else {
    Serial.printf("[ble] NVS unavailable; picks start empty\n");
  }
  if (!NimBLEDevice::init("")) {
    Serial.println("[ble] initialization failed");
    return;
  }
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&s_callbacks, true);
  scan->setMaxResults(0);  /* retain only the parsed readings */
  scan->setActiveScan(false);
  scan->setInterval(100);
  scan->setWindow(99);
  s_last_refresh_ms = millis() - kRefreshMs;
  s_ble_ready = true;
  Serial.println("[ble] ready (ATC scan)");
}

void ble_loop(uint32_t now_ms) {
  if (!s_ble_ready) return;
  ScanUpdates updates;
  portENTER_CRITICAL(&s_scan_lock);
  updates = s_updates;
  s_updates.count = 0;
  s_updates.ended = false;
  portEXIT_CRITICAL(&s_scan_lock);
  for (int i = 0; i < updates.count; i++) {
    const BleDiscovered &d = updates.readings[i];
    BleAtcReading reading{};
    memcpy(reading.mac, d.mac, sizeof(reading.mac));
    reading.temp_c = d.temp_c;
    reading.humidity = d.humidity;
    reading.battery_pct = d.battery_pct;
    memcpy(reading.name, d.name, sizeof(reading.name));
    ble_table_upsert(&s_table, &reading, d.rssi, d.last_seen_ms);
    const int slot = ble_room_slot(d.mac);
    if (slot >= 0) s_last[slot] = {d.temp_c, true};
  }
  if (updates.count > 0) ++g_ble_gen;

  if (s_scanning && updates.ended) {
    s_scanning = false;
    ++g_ble_gen;
    Serial.printf("[ble] scan done: %u advertisements, %u ATC1441 packets (reason %d)\n",
                  updates.advertisements, updates.valid_packets, updates.reason);
  }
  if (s_scanning && now_ms - s_last_scan_start_ms > kScanMs + 5000) {
    NimBLEDevice::getScan()->stop();
    s_scanning = false;
    if (s_search_started && s_search_start_ms == s_last_scan_start_ms)
      s_search_failed = true;
    ++g_ble_gen;
    Serial.println("[ble] scan watchdog: no completion");
  }

  int count_before_prune = s_table.count;
  ble_table_prune(&s_table, now_ms);
  if (s_table.count != count_before_prune) ++g_ble_gen;
  if (s_scan_pending && !s_scanning && wifi_radio_free()) {
    s_scan_pending = false;
    s_search_started = start_scan(now_ms, true);
    s_search_start_ms = now_ms;
    s_search_failed = !s_search_started;
    ++g_ble_gen;
    return;
  }
  bool any_picked = false;
  for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot) any_picked |= ble_slot_has(slot);
  if (any_picked && !s_scanning && !s_scan_pending &&
      now_ms - s_last_refresh_ms >= kRefreshMs && wifi_radio_free()) {
    s_last_refresh_ms = now_ms;
    start_scan(now_ms, false);
  }
}

void ble_request_scan(void) {
  s_search_failed = !s_ble_ready;
  if (s_scanning && s_search_started && s_search_start_ms == s_last_scan_start_ms) return;
  s_search_started = false;
  s_scan_pending = s_ble_ready;
  ++g_ble_gen;
}

bool ble_scanning(void) {
  return s_scan_pending || (s_scanning && s_search_start_ms == s_last_scan_start_ms);
}

bool ble_scan_failed(void) { return s_search_failed; }

int ble_search_results(BleDiscovered *out) {
  if (!s_search_started) return 0;
  int count = 0;
  for (int i = 0; i < s_table.count; ++i) {
    const BleDiscovered &item = s_table.items[i];
    if (static_cast<int32_t>(item.last_seen_ms - s_search_start_ms) >= 0)
      out[count++] = item;
  }
  return count;
}

bool ble_slot_has(int slot) {
  return slot >= 0 && slot < BLE_SLOT_COUNT && !ble_mac_is_zero(s_rooms[slot].mac);
}

const char *ble_room_name(int slot) {
  return ble_slot_has(slot) ? s_rooms[slot].name : "";
}

int ble_room_slot(const uint8_t mac[6]) {
  for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot)
    if (ble_slot_has(slot) && ble_mac_equal(mac, s_rooms[slot].mac)) return slot;
  return -1;
}

BleRoomResult ble_assign(const uint8_t mac[6], const char *room) {
  while (*room == ' ') ++room;
  size_t length = strlen(room);
  while (length && room[length - 1] == ' ') --length;
  if (!length) return BLE_ROOM_EMPTY;
  if (length >= BLE_ROOM_NAME_SIZE || ble_mac_is_zero(mac)) return BLE_ROOM_SAVE_FAILED;

  int slot = ble_room_slot(mac);
  if (slot < 0) {
    for (int i = 0; i < BLE_SLOT_COUNT; ++i) {
      if (!ble_slot_has(i)) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) return BLE_ROOM_FULL;

  RoomSensor entry{};
  memcpy(entry.mac, mac, sizeof(entry.mac));
  memcpy(entry.name, room, length);
  return save_room(slot, entry) ? BLE_ROOM_SAVED : BLE_ROOM_SAVE_FAILED;
}

bool ble_clear(int slot) {
  return ble_slot_has(slot) && save_room(slot, {});
}

bool ble_slot_temp_c(int slot, float *temp_c, uint32_t now_ms) {
  if (!ble_slot_has(slot) || !temp_c) return false;
  const BleDiscovered *d = ble_table_find(&s_table, s_rooms[slot].mac);
  if (!d) return false;
  if (now_ms - d->last_seen_ms > BLE_SLOT_STALE_MS) return false;
  *temp_c = d->temp_c;
  return true;
}

bool ble_last_display_temp_c(int slot, float *temp_c) {
  if (!temp_c || !ble_slot_has(slot) || !s_last[slot].valid) return false;
  *temp_c = s_last[slot].temp_c;
  return true;
}
