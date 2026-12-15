/* BLE room sensors — ATC1441 advertisement parser + discovered list.
 *
 * The panel has no Home Assistant link and no ESPHome: it listens
 * for the BLE advertisements itself. The sensors are Xiaomi
 * LYWSD03MMC running the ATC1441 custom firmware (the same sensors
 * the headless node reads with ESPHome's atc_mithermometer). This
 * file is pure C++ with no Arduino / NimBLE dependency so the host
 * unit tests exercise the exact parser the panel ships.
 *
 * ATC1441 advertising format (atc1441/ATC_MiThermometer README,
 * confirmed against ESPHome's atc_mithermometer.cpp parse_message_):
 * service data on UUID 0x181A, exactly 13 bytes:
 *   [0..5]  MAC, display order (A4:C1:38:..)
 *   [6..7]  temperature, int16 big-endian, 0.1 deg C
 *   [8]     humidity, %
 *   [9]     battery, %
 *   [10..11] battery, uint16 big-endian, mV
 *   [12]    frame counter (duplicate suppression; the panel does
 *           not need it — every packet refreshes the reading)
 * NOT parsed: the pvvx "Custom" 15-byte format (0.01 units) and
 * BTHome. ESPHome's atc_mithermometer rejects those too (it
 * requires exactly 13 bytes), so a sensor the node cannot read
 * the panel cannot read either — one format, one behaviour.
 */
#ifndef PANEL_BLE_ATC_H
#define PANEL_BLE_ATC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BLE_ATC_SVC_LEN 13
#define BLE_ATC_UUID 0x181Au
#define BLE_DISCOVERED_MAX 8
#define BLE_SENSOR_NAME_SIZE 25
/* A selected sensor older than this is "no signal", not a
 * temperature: the node's steering law uses the same 900 s
 * silence guard, so the panel and the node agree on stale. */
#define BLE_SLOT_STALE_MS (10u * 60u * 1000u)
/* Discovered entries older than this drop off the picker list. */
#define BLE_DISCOVERED_STALE_MS (5u * 60u * 1000u)

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint8_t mac[6];
  float temp_c;
  uint8_t humidity;
  uint8_t battery_pct;
  uint16_t battery_mv;
  uint8_t counter;
  char name[BLE_SENSOR_NAME_SIZE];
} BleAtcReading;

/* Parse one 13-byte ATC1441 service-data payload. Plausibility
 * ranges are the sensor's own: -40..85 C, 0..100 % humidity and
 * battery. Returns false on wrong length or an out-of-range
 * field; *out is untouched then. */
static inline bool ble_atc_parse_service_data(const uint8_t *data, size_t len,
                                              BleAtcReading *out) {
  if (!data || !out || len != BLE_ATC_SVC_LEN) return false;
  int16_t temp_raw = (int16_t)(((uint16_t)data[6] << 8) | data[7]);
  float temp_c = temp_raw / 10.0f;
  uint16_t mv_raw = (uint16_t)(((uint16_t)data[10] << 8) | data[11]);
  if (temp_c < -40.0f || temp_c > 85.0f) return false;
  if (data[8] > 100 || data[9] > 100) return false;
  memcpy(out->mac, data, 6);
  out->temp_c = temp_c;
  out->humidity = data[8];
  out->battery_pct = data[9];
  out->battery_mv = mv_raw;
  out->counter = data[12];
  memset(out->name, 0, sizeof(out->name));
  return true;
}

/* Walk a raw advertising payload (AD structures: length, type,
 * value) and parse the first 0x16 service-data block whose UUID
 * is 0x181A. Truncated or malformed structures stop the walk
 * safely — an attacker-shaped packet cannot run the walk off
 * the end of the buffer. */
static inline bool ble_atc_parse_advertisement(const uint8_t *payload, size_t len,
                                               BleAtcReading *out) {
  if (!payload || !out) return false;
  size_t off = 0;
  while (off + 1 < len) {
    uint8_t ad_len = payload[off];
    if (ad_len == 0) break;
    if (off + 1u + ad_len > len) break; /* truncated tail */
    uint8_t type = payload[off + 1];
    if (type == 0x16 && ad_len >= 3) {
      uint16_t uuid = (uint16_t)(payload[off + 2] | ((uint16_t)payload[off + 3] << 8));
      if (uuid == BLE_ATC_UUID) {
        return ble_atc_parse_service_data(payload + off + 4, ad_len - 3, out);
      }
    }
    off += 1u + ad_len;
  }
  return false;
}

/* Complete local name (0x09) takes precedence over a shortened name
 * (0x08). NimBLE appends the scan response to the advertising payload. */
static inline void ble_atc_read_name(const uint8_t *payload, size_t len,
                                     char name[BLE_SENSOR_NAME_SIZE]) {
  memset(name, 0, BLE_SENSOR_NAME_SIZE);
  bool shortened = false;
  for (size_t off = 0; off + 1 < len;) {
    const size_t size = payload[off];
    if (!size || off + 1 + size > len) return;
    const uint8_t type = payload[off + 1];
    if (size > 1 && (type == 0x09 || (type == 0x08 && !shortened))) {
      size_t n = 0;
      while (n < size - 1 && n < BLE_SENSOR_NAME_SIZE - 1) {
        uint8_t ch = payload[off + 2 + n];
        if (ch < 32 || ch > 126) break;
        ++n;
      }
      while (n && payload[off + 1 + n] == ' ') --n;
      if (n) {
        memcpy(name, payload + off + 2, n);
        name[n] = '\0';
        if (type == 0x09) return;
        shortened = true;
      }
    }
    off += 1 + size;
  }
}

/* "A4:C1:38:05:9F:8D" — needs 18 bytes (17 chars + NUL). */
static inline void ble_mac_format(const uint8_t mac[6], char *buf, size_t n) {
  if (!buf || n == 0) return;
  static const char hex[] = "0123456789ABCDEF";
  if (!mac) {
    buf[0] = '\0';
    return;
  }
  size_t need = 18;
  if (n < need) {
    buf[0] = '\0';
    return;
  }
  size_t o = 0;
  for (int i = 0; i < 6; i++) {
    if (i) buf[o++] = ':';
    buf[o++] = hex[mac[i] >> 4];
    buf[o++] = hex[mac[i] & 0x0F];
  }
  buf[o] = '\0';
}

static inline bool ble_mac_is_zero(const uint8_t mac[6]) {
  if (!mac) return true;
  for (int i = 0; i < 6; i++)
    if (mac[i]) return false;
  return true;
}

static inline bool ble_mac_equal(const uint8_t a[6], const uint8_t b[6]) {
  return a && b && memcmp(a, b, 6) == 0;
}

/* Parse "A4:C1:38:05:9F:8D" (or the same 12 hex digits without
 * colons), either case. Anything else is rejected. */
static inline bool ble_mac_parse(const char *str, uint8_t mac[6]) {
  if (!str || !mac) return false;
  int nibbles = 0;
  uint8_t cur = 0;
  bool have_nibble = false;
  for (const char *p = str; *p; p++) {
    char c = *p;
    int v;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    else if (c == ':') continue;
    else return false;
    if (!have_nibble) {
      cur = (uint8_t)(v << 4);
      have_nibble = true;
    } else {
      if (nibbles >= 6) return false;
      mac[nibbles++] = (uint8_t)(cur | v);
      have_nibble = false;
    }
  }
  return nibbles == 6 && !have_nibble;
}

/* ---- discovered-sensor table (fixed pool, no allocation) ---- */
typedef struct {
  uint8_t mac[6];
  float temp_c;
  uint8_t humidity;
  uint8_t battery_pct;
  int rssi;
  uint32_t last_seen_ms;
  char name[BLE_SENSOR_NAME_SIZE];
} BleDiscovered;

typedef struct {
  BleDiscovered items[BLE_DISCOVERED_MAX];
  int count;
} BleTable;

static inline void ble_table_init(BleTable *t) {
  if (!t) return;
  t->count = 0;
  memset(t->items, 0, sizeof(t->items));
}

/* Insert or refresh one reading. Full table: the weakest-RSSI
 * entry is evicted, so a new sensor next to the panel always
 * makes the list. Entries stay sorted strongest-first. */
static inline void ble_table_upsert(BleTable *t, const BleAtcReading *r, int rssi,
                                    uint32_t now_ms) {
  if (!t || !r) return;
  int at = -1;
  for (int i = 0; i < t->count; i++) {
    if (ble_mac_equal(t->items[i].mac, r->mac)) {
      at = i;
      break;
    }
  }
  if (at < 0) {
    if (t->count < BLE_DISCOVERED_MAX) {
      at = t->count++;
    } else {
      at = 0;
      for (int i = 1; i < t->count; i++)
        if (t->items[i].rssi < t->items[at].rssi) at = i;
    }
    t->items[at].name[0] = '\0';
  }
  if (r->name[0]) memcpy(t->items[at].name, r->name, sizeof(r->name));
  memcpy(t->items[at].mac, r->mac, 6);
  t->items[at].temp_c = r->temp_c;
  t->items[at].humidity = r->humidity;
  t->items[at].battery_pct = r->battery_pct;
  t->items[at].rssi = rssi;
  t->items[at].last_seen_ms = now_ms;
  /* strongest first (insertion sort, 8 entries max) */
  for (int i = 1; i < t->count; i++) {
    BleDiscovered tmp = t->items[i];
    int j = i - 1;
    while (j >= 0 && t->items[j].rssi < tmp.rssi) {
      t->items[j + 1] = t->items[j];
      j--;
    }
    t->items[j + 1] = tmp;
  }
}

static inline void ble_table_prune(BleTable *t, uint32_t now_ms) {
  if (!t) return;
  int w = 0;
  for (int i = 0; i < t->count; i++) {
    if (now_ms - t->items[i].last_seen_ms > BLE_DISCOVERED_STALE_MS) continue;
    if (w != i) t->items[w] = t->items[i];
    w++;
  }
  t->count = w;
}

static inline const BleDiscovered *ble_table_find(const BleTable *t, const uint8_t mac[6]) {
  if (!t || !mac) return NULL;
  for (int i = 0; i < t->count; i++)
    if (ble_mac_equal(t->items[i].mac, mac)) return &t->items[i];
  return NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* PANEL_BLE_ATC_H */
