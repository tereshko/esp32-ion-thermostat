/* BLE room sensors — panel-side manager.
 *
 * The panel listens for ATC1441 advertisements itself (see
 * ble_atc.h) and lets the owner pick which physical sensor feeds
 * the Nursery and Bedroom rows on the Sensors screen — buy a
 * sensor, put it in the room, pick it on the screen, no new
 * build. The pick is stored in NVS ("panel" namespace, keys
 * "nur_mac" / "bed_mac") and survives reboots.
 *
 * The panel has no steering law yet: the only consumer of a
 * picked sensor today is the Sensors screen. The future panel
 * steering law reads its input here, not from a MAC:
 * ble_nursery_temp_c() returns the picked nursery sensor's
 * temperature in deg C, or false when nothing is picked or the
 * reading is stale (older than BLE_SLOT_STALE_MS). That is the
 * same 10-minute silence rule the headless node applies to its
 * BLE sensor, so the two firmwares agree on "no signal".
 *
 * Radio: passive scans only (the advertisements are broadcasts;
 * nothing connects), 5 s per scan. A scan runs on picker entry
 * and on "Scan again"; while a sensor is picked, a refresh scan
 * runs every 60 s so the reading stays fresh without keeping
 * the radio busy. Wi-Fi is untouched — the scan is short and
 * passive, and ble_loop only starts one when no Wi-Fi scan or
 * connect is in flight (g_wifi_state, net.h); a weather fetch
 * in its own task is receive-side traffic the passive scan
 * time-shares with, the same way the radio already shares
 * Wi-Fi scanning and the fetch.
 */
#ifndef PANEL_BLE_SENSORS_H
#define PANEL_BLE_SENSORS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ble_atc.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  BLE_SLOT_NURSERY = 0,
  BLE_SLOT_BEDROOM = 1,
  BLE_SLOT_COUNT = 2,
};

/* Bumped on every list or selection change; refresh_ui mixes it
 * into the screen signature like net.cpp's g_scan_gen. */
extern uint32_t g_ble_gen;

void ble_init(void);        /* load the picks from NVS, init the BLE stack */
void ble_loop(uint32_t now_ms); /* refresh scans, expiry; call from loop() */
void ble_request_scan(void);    /* start a 5 s passive scan now (coalesces) */
bool ble_scanning(void);

int ble_discovered_count(void);
const BleDiscovered *ble_discovered_get(int i);

bool ble_slot_has(int slot);
bool ble_slot_mac_str(int slot, char *buf, size_t n); /* "A4:C1:38:05:9F:8D" */
void ble_assign(int slot, const uint8_t mac[6]);      /* pick + persist */
void ble_clear(int slot);                             /* unpick + persist */

/* Picked sensor's temperature, deg C. False when nothing is
 * picked or the last packet is older than BLE_SLOT_STALE_MS. */
bool ble_slot_temp_c(int slot, float *temp_c, uint32_t now_ms);

/* Future steering-law input: the nursery slot, deg C. False
 * when nothing is picked or the reading is stale. */
bool ble_nursery_temp_c(float *temp_c, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* PANEL_BLE_SENSORS_H */
