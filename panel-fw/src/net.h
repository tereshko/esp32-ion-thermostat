/* Panel networking: Wi-Fi provisioning + Open-Meteo weather.
 *
 * Added 2026-12-09 (owner: "implement the functionality").
 * Until this build the panel had no radio use at all; the two
 * jobs here are the ones the owner approved:
 *   1. Wi-Fi provisioning FROM THE PANEL SCREEN (owner rule,
 *      2026-12-05): scan on the Wi-Fi screen, pick a network,
 *      type the password on the panel keyboard. Credentials
 *      persist only as the "cred" blob in NVS namespace "netcfg".
 *      The old "ssid" / "pass" keys are read for migration.
 *   2. Weather by ZIP code (NVS key "zip" in the same
 *      namespace) from Open-Meteo — free, no API key.
 *
 * Design: everything runs in a polled state machine
 * (net_loop(), called from the Arduino loop next to the other
 * housekeeping ticks). Nothing here touches LVGL; the UI reads
 * the plain globals below in refresh_ui() and issues commands
 * through the net_request_*() functions. Scans and connects
 * use ESP-IDF scan events and Arduino STA status; switching
 * networks waits for disconnect across loop passes. Weather GETs are blocking by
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
#include <time.h>
#include <stdbool.h>

/* ---------------- Wi-Fi UI state ---------------- */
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
extern int g_wifi_state;            /* WifiUiState */

/* Live link facts, independent of the current UI operation. */
extern bool g_wifi_connected;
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
/* NOT "g_scan": the ESP32-S3 ROM linker script defines g_scan
 * (the Wi-Fi driver's scan state), and the linker placed a global
 * of that name on top of it — every finished scan overwrote the
 * driver's state and crashed the panel (2026-12-10).
 * tools/check_rom_symbols.py fails the build on such clashes. */
extern ScanNet g_wifi_scan_list[WIFI_SCAN_MAX];
extern int g_scan_count;
extern bool g_scan_failed;
/* Bumped whenever the result set is replaced, so refresh_ui
 * can refill the on-screen rows exactly once per new set. */
extern uint32_t g_scan_gen;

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

/* ---------------- clock (2026-12-11) ----------------
 * Wall time for the standby screen. AUTO: SNTP
 * (pool.ntp.org) runs only while Wi-Fi is Connected and no
 * scan/connect is in flight (the radio discipline above);
 * the timezone comes from the ZIP code — the Open-Meteo
 * geocode answer carries the IANA zone, stored in NVS
 * ("tz" / "tzoff" in netcfg) next to the ZIP itself, so the
 * one shared ZIP drives weather and timezone alike. Before
 * a ZIP is set (no zone known) the clock stays invalid.
 * MANUAL: the Time screen sets the wall time directly;
 * it does not shift for DST and is lost on power loss.
 * g_clock_valid is the UI's only gate: false shows "--:--". */
extern bool g_clock_valid;
extern char g_clock_tz[48];   /* IANA zone in use, "" = none yet */
time_t clock_now(void);  /* time(nullptr); a seam so the host
                          * harness can frame a fixed wall time */
void clock_set_source_auto(bool auto_mode);
void clock_apply_manual(int hour24, int minute);

/* ---------------- firmware-side lifecycle (main.cpp) ----- */
void net_init(void);   /* load NVS creds/ZIP; auto-connect */
void net_loop(void);   /* poll the state machine */

#endif /* PANEL_NET_H */
