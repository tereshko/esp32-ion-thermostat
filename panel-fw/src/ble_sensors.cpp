/* BLE room sensors — device implementation (Arduino + NimBLE).
 *
 * Passive scans only: the ATC advertisements are broadcasts,
 * nothing ever connects. Scan results arrive on the NimBLE host
 * task, so the callback only parses (pure, fast) into a staging
 * slot and raises a flag; ble_loop() — the Arduino loop task —
 * merges staging into the table the UI reads. No lock, no
 * allocation in the callback path.
 *
 * Radio discipline: a scan starts only when no Wi-Fi scan or
 * connect is in flight (g_wifi_state). ble_request_scan() from
 * the UI only raises a pending flag; ble_loop() starts the scan
 * when the radio allows. A scan already running coalesces.
 * Background refresh scans run only while at least one slot
 * has a sensor picked, every 60 s, so an unpicked panel never
 * spends radio time on BLE.
 */
#include "ble_sensors.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>

#include "net.h"

uint32_t g_ble_gen = 0;

namespace {

constexpr uint32_t kScanMs = 5000;      /* one picker scan */
constexpr uint32_t kRefreshMs = 60000;  /* background refresh cadence */
constexpr int kStagingMax = 8;

Preferences s_prefs;
BleTable s_table;
BleDiscovered s_staging[kStagingMax];
int s_staging_count = 0;
volatile bool s_staging_dirty = false;

uint8_t s_slot_mac[BLE_SLOT_COUNT][6] = {{0}, {0}};
bool s_slot_set[BLE_SLOT_COUNT] = {false, false};
const char *kSlotKey[BLE_SLOT_COUNT] = {"nur_mac", "bed_mac"};

bool s_ble_ready = false;
bool s_scanning = false;
bool s_scan_pending = false;
uint32_t s_last_scan_start_ms = 0;
uint32_t s_last_refresh_ms = 0;

bool wifi_radio_free(void) {
  return g_wifi_state != WIFI_UI_SCANNING && g_wifi_state != WIFI_UI_CONNECTING;
}

void save_slot(int slot) {
  if (slot < 0 || slot >= BLE_SLOT_COUNT) return;
  char mac_str[18];
  if (!s_slot_set[slot]) {
    if (s_prefs.begin("panel", false)) {
      s_prefs.remove(kSlotKey[slot]);
      s_prefs.end();
    }
    return;
  }
  ble_mac_format(s_slot_mac[slot], mac_str, sizeof(mac_str));
  if (s_prefs.begin("panel", false)) {
    if (s_prefs.putString(kSlotKey[slot], mac_str))
      Serial.printf("[ble] saved %s=%s\n", kSlotKey[slot], mac_str);
    else
      Serial.printf("[ble] WARNING: NVS save %s failed; will retry on next pick\n",
                    kSlotKey[slot]);
    s_prefs.end();
  } else {
    Serial.printf("[ble] WARNING: NVS open failed; pick kept in RAM only\n");
  }
}

/* NimBLE-Arduino 2.6.0 API: callbacks receive a pointer, the
 * scan is started with a millisecond duration and returns at
 * once (completion lands in onScanEnd), and the raw payload is
 * a byte vector. */
class BleScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *dev) override {
    if (!dev) return;
    BleAtcReading r;
    const std::vector<uint8_t> &payload = dev->getPayload();
    if (payload.empty()) return;
    if (!ble_atc_parse_advertisement(payload.data(), payload.size(), &r)) return;
    /* staging: same MAC refreshes its slot, else append while
     * there is room; a full staging ring drops the packet —
     * the next advertisement (every ~5 s per sensor) retries. */
    for (int i = 0; i < s_staging_count; i++) {
      if (ble_mac_equal(s_staging[i].mac, r.mac)) {
        s_staging[i].temp_c = r.temp_c;
        s_staging[i].humidity = r.humidity;
        s_staging[i].battery_pct = r.battery_pct;
        s_staging[i].rssi = dev->getRSSI();
        s_staging[i].last_seen_ms = millis();
        s_staging_dirty = true;
        return;
      }
    }
    if (s_staging_count < kStagingMax) {
      BleDiscovered *d = &s_staging[s_staging_count++];
      memcpy(d->mac, r.mac, 6);
      d->temp_c = r.temp_c;
      d->humidity = r.humidity;
      d->battery_pct = r.battery_pct;
      d->rssi = dev->getRSSI();
      d->last_seen_ms = millis();
      s_staging_dirty = true;
    }
  }
  void onScanEnd(const NimBLEScanResults &results, int reason) override {
    (void)results;
    (void)reason;
    s_scanning = false;
    g_ble_gen++;
    Serial.printf("[ble] scan done: %d sensors\n", s_table.count);
  }
};

BleScanCallbacks s_callbacks;

bool start_scan(uint32_t now_ms) {
  if (!s_ble_ready || s_scanning) return false;
  NimBLEScan *scan = NimBLEDevice::getScan();
  if (!scan) return false;
  scan->setScanCallbacks(&s_callbacks, true); /* want duplicates:
                                                  refresh readings inside one scan */
  scan->setActiveScan(false); /* passive: advertisements only */
  scan->setInterval(100);
  scan->setWindow(99);
  s_staging_count = 0;
  /* duration is milliseconds; start() returns at once, the
   * end lands in onScanEnd — the loop never blocks on BLE. */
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
    for (int slot = 0; slot < BLE_SLOT_COUNT; slot++) {
      char mac_str[18] = "";
      s_prefs.getString(kSlotKey[slot], mac_str, sizeof(mac_str));
      if (mac_str[0] && ble_mac_parse(mac_str, s_slot_mac[slot]) &&
          !ble_mac_is_zero(s_slot_mac[slot])) {
        s_slot_set[slot] = true;
        Serial.printf("[ble] loaded %s=%s\n", kSlotKey[slot], mac_str);
      } else if (mac_str[0]) {
        Serial.printf("[ble] stored %s invalid (%s) -> cleared\n", kSlotKey[slot],
                      mac_str);
      }
    }
    s_prefs.end();
  } else {
    Serial.printf("[ble] NVS unavailable; picks start empty\n");
  }
  BLEDevice::init("");
  s_ble_ready = true;
  Serial.printf("[ble] ready (passive ATC scan)\n");
}

void ble_loop(uint32_t now_ms) {
  if (!s_ble_ready) return;
  if (s_staging_dirty) {
    s_staging_dirty = false;
    for (int i = 0; i < s_staging_count; i++) {
      BleAtcReading r;
      memcpy(r.mac, s_staging[i].mac, 6);
      r.temp_c = s_staging[i].temp_c;
      r.humidity = s_staging[i].humidity;
      r.battery_pct = s_staging[i].battery_pct;
      r.battery_mv = 0;
      r.counter = 0;
      ble_table_upsert(&s_table, &r, s_staging[i].rssi, s_staging[i].last_seen_ms);
    }
    s_staging_count = 0;
    g_ble_gen++;
  }
  /* a scan that never called back (radio trouble) must not
   * wedge the pending flag forever */
  if (s_scanning && now_ms - s_last_scan_start_ms > kScanMs + 5000) {
    s_scanning = false;
    g_ble_gen++;
    Serial.printf("[ble] scan watchdog: no completion, released\n");
  }
  ble_table_prune(&s_table, now_ms);
  if (s_scan_pending && !s_scanning && wifi_radio_free()) {
    s_scan_pending = false;
    start_scan(now_ms);
    return;
  }
  bool any_picked = s_slot_set[BLE_SLOT_NURSERY] || s_slot_set[BLE_SLOT_BEDROOM];
  if (any_picked && !s_scanning && !s_scan_pending &&
      now_ms - s_last_refresh_ms >= kRefreshMs && wifi_radio_free()) {
    start_scan(now_ms);
  }
}

void ble_request_scan(void) {
  if (s_scanning) return;
  s_scan_pending = true;
}

bool ble_scanning(void) { return s_scanning || s_scan_pending; }

int ble_discovered_count(void) { return s_table.count; }

const BleDiscovered *ble_discovered_get(int i) {
  if (i < 0 || i >= s_table.count) return nullptr;
  return &s_table.items[i];
}

bool ble_slot_has(int slot) {
  if (slot < 0 || slot >= BLE_SLOT_COUNT) return false;
  return s_slot_set[slot];
}

bool ble_slot_mac_str(int slot, char *buf, size_t n) {
  if (slot < 0 || slot >= BLE_SLOT_COUNT || !s_slot_set[slot]) return false;
  ble_mac_format(s_slot_mac[slot], buf, n);
  return true;
}

void ble_assign(int slot, const uint8_t mac[6]) {
  if (slot < 0 || slot >= BLE_SLOT_COUNT || !mac || ble_mac_is_zero(mac)) return;
  memcpy(s_slot_mac[slot], mac, 6);
  s_slot_set[slot] = true;
  save_slot(slot);
  g_ble_gen++;
  char mac_str[18];
  ble_mac_format(mac, mac_str, sizeof(mac_str));
  Serial.printf("[ble] slot %d <- %s\n", slot, mac_str);
}

void ble_clear(int slot) {
  if (slot < 0 || slot >= BLE_SLOT_COUNT || !s_slot_set[slot]) return;
  memset(s_slot_mac[slot], 0, 6);
  s_slot_set[slot] = false;
  save_slot(slot);
  g_ble_gen++;
  Serial.printf("[ble] slot %d cleared\n", slot);
}

bool ble_slot_temp_c(int slot, float *temp_c, uint32_t now_ms) {
  if (slot < 0 || slot >= BLE_SLOT_COUNT || !s_slot_set[slot] || !temp_c)
    return false;
  const BleDiscovered *d = ble_table_find(&s_table, s_slot_mac[slot]);
  if (!d) return false;
  if (now_ms - d->last_seen_ms > BLE_SLOT_STALE_MS) return false;
  *temp_c = d->temp_c;
  return true;
}

bool ble_nursery_temp_c(float *temp_c, uint32_t now_ms) {
  return ble_slot_temp_c(BLE_SLOT_NURSERY, temp_c, now_ms);
}
