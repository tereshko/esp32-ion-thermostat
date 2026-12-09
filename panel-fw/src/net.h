/* Panel networking: Wi-Fi provisioning + Open-Meteo weather.
 *
 * Added 2026-12-09 (owner: "implement the functionality").
 * Until this build the panel had no radio use at all; the two
 * jobs here are the ones the owner approved:
 *   1. Wi-Fi provisioning FROM THE PANEL SCREEN (owner rule,
 *      2026-12-05): scan on the Wi-Fi screen, pick a network,
 *      type the password on the panel keyboard. Credentials
 *      live ONLY in NVS (Preferences namespace "netcfg", keys
 *      "ssid" / "pass") and are never compiled in.
 *   2. Weather by ZIP code (NVS key "zip" in the same
 *      namespace) from Open-Meteo — free, no API key.
 *
 * Design: everything runs in a polled state machine
 * (net_loop(), called from the Arduino loop next to the other
 * housekeeping ticks). Nothing here touches LVGL; the UI reads
 * the plain globals below in refresh_ui() and issues commands
 * through the net_request_*() functions. Scans and connects
 * use the Arduino WiFi async APIs, so the UI never blocks on
 * the radio; the weather fetch's HTTPS GETs are blocking by
 * nature, so they run in a dedicated task on the other core
 * (see net.cpp) and only their results cross into the
 * globals below.
 *
 * Radio discipline (owner rule, 2026-12-09): no network
 * operations beyond getting connected while the status is not
 * Connected — a weather cycle is issued only from the
 * connected-idle state, and a scan/connect requested during
 * a fetch queues behind it (the fetch yields at its own
 * checkpoints). Scan, connect, restore and fetch never
 * overlap; net_loop() is the single owner of that order.
 *
 * The host-render harness does NOT link net.cpp: it defines
 * these same globals and command functions with stub data
 * (tools/host-render/host_main.cpp), so the frames show the
 * list / password / weather screens without a radio. */
#ifndef PANEL_NET_H
#define PANEL_NET_H

#include <stdint.h>
#include <stdbool.h>

/* ---------------- Wi-Fi UI state ----------------
 * One variable the whole UI reads. Transitions are driven by
 * net.cpp's state machine; the UI only requests actions. */
enum WifiUiState {
  WIFI_UI_IDLE = 0,     /* radio on, not connected, nothing listed */
  WIFI_UI_SCANNING,     /* an async scan is running */
  WIFI_UI_LIST,         /* not connected, scan results on screen */
  WIFI_UI_CONNECTING,   /* a connect attempt is in flight */
  WIFI_UI_CONNECTED,    /* connected; info view */
  WIFI_UI_CONNECTED_LIST, /* connected, browsing the scan list
                           * (the "Change network" view) */
  WIFI_UI_FAILED        /* last attempt failed; g_wifi_err says
                         * why, the scan list stays under it */
};
extern volatile int g_wifi_state;   /* WifiUiState */

/* Connected-network facts (valid while CONNECTED*). */
extern char g_wifi_ssid[33];
extern char g_wifi_ip[16];
extern int  g_wifi_rssi;            /* dBm, 0 = unknown */
extern char g_wifi_err[48];         /* last failure, plain text */

/* ---------------- scan results ---------------- */
#define WIFI_SCAN_MAX 16
struct ScanNet {
  char ssid[33];
  int  rssi;            /* dBm */
  bool secured;
};
extern ScanNet g_scan[WIFI_SCAN_MAX];
extern volatile int g_scan_count;
/* Bumped whenever the result set is replaced, so refresh_ui
 * can refill the on-screen rows exactly once per new set. */
extern volatile int g_scan_gen;

/* ---------------- weather ---------------- */
struct WeatherData {
  bool  has;            /* a fetch has succeeded at least once */
  float temp_f;         /* current temperature, deg F */
  int   hi_f, lo_f;     /* today's high / low, deg F */
  int   code;           /* WMO weather code (Open-Meteo) */
  char  place[48];      /* "Staten Island, New York" */
};
extern WeatherData g_wx;
extern char g_wx_zip[6];            /* "" = not set */

/* ---------------- commands (UI -> net) ---------------- */
void net_request_scan(void);
/* pass = "" connects to an open network. A successful connect
 * is the ONLY path that stores credentials (a failed attempt
 * never overwrites the stored working pair). */
void net_request_connect(const char *ssid, const char *pass);
void net_set_zip(const char *zip);  /* persists + refetches */

/* WMO weather code -> the panel's condition words. */
const char *wx_condition_text(int code);

/* ---------------- firmware-side lifecycle (main.cpp) ----- */
void net_init(void);   /* load NVS creds/ZIP; auto-connect */
void net_loop(void);   /* poll the state machine */

#endif /* PANEL_NET_H */
