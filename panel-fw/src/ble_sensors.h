/* BLE discovery, saved sensor-to-room bindings, and live readings.
 * Manual discovery also requests scan responses for Bluetooth names.
 * Background refresh is passive. Both defer to Wi-Fi scan/connect.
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
  BLE_SLOT_COUNT = 8,
  BLE_ROOM_NAME_SIZE = 25,
};

/* Bumped on every list or selection change; refresh_ui mixes it
 * into the screen signature like net.cpp's g_scan_gen. */
extern uint32_t g_ble_gen;

void ble_init(void);        /* load the picks from NVS, init the BLE stack */
void ble_loop(uint32_t now_ms); /* refresh scans, expiry; call from loop() */
void ble_request_scan(void);    /* request a passive search (coalesces) */
bool ble_scanning(void);

bool ble_scan_failed(void);
int ble_search_results(BleDiscovered *out);  /* room for BLE_DISCOVERED_MAX entries */

bool ble_slot_has(int slot);
const char *ble_room_name(int slot); /* empty if unassigned */
int ble_room_slot(const uint8_t mac[6]); /* -1 if unassigned */
enum BleRoomResult {
  BLE_ROOM_SAVED, BLE_ROOM_EMPTY, BLE_ROOM_FULL, BLE_ROOM_SAVE_FAILED,
};
enum BleRoomResult ble_assign(const uint8_t mac[6], const char *room);
bool ble_clear(int slot);

/* Display only. Never use an expired sample for control or averaging. */
bool ble_last_display_temp_c(int slot, float *temp_c);

/* Picked sensor's temperature, deg C. False when nothing is
 * picked or the last packet is older than BLE_SLOT_STALE_MS. */
bool ble_slot_temp_c(int slot, float *temp_c, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* PANEL_BLE_SENSORS_H */
