/* Panel networking implementation — see net.h for the design.
 *
 * State machine, polled from loop() via net_loop(). Two jobs:
 * Wi-Fi provisioning (scan / connect, credentials in NVS only)
 * and the Open-Meteo weather fetch (ZIP -> geocode -> forecast,
 * every 30 min while connected).
 *
 * NVS: Preferences namespace "netcfg", keys "ssid", "pass",
 * "zip". The password is written ONLY after a connect with it
 * has succeeded — a failed attempt never overwrites the stored
 * working pair — and it is never printed to Serial.
 *
 * RADIO DISCIPLINE (owner rule, 2026-12-09): while the Wi-Fi
 * status is not Connected the firmware performs NO network
 * operations beyond getting connected — weather exists only on
 * top of an established connection. Scan, connect and restore
 * are the priority jobs; a weather fetch never overlaps them.
 * If a fetch is in flight when a scan/connect is requested,
 * the request is queued and the fetch is asked to yield at its
 * own checkpoints (before the cycle and between its two GETs);
 * the queued job starts the moment the cycle ends. One owner:
 * this file's loop-task state machine — the fetch task only
 * executes a fully-issued cycle and publishes its result. */
#include "net.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

volatile int g_wifi_state = WIFI_UI_IDLE;
char g_wifi_ssid[33] = "";
char g_wifi_ip[16] = "";
int  g_wifi_rssi = 0;
char g_wifi_err[48] = "";

ScanNet g_scan[WIFI_SCAN_MAX];
volatile int g_scan_count = 0;
volatile int g_scan_gen = 0;

WeatherData g_wx = {false, 0.0f, 0, 0, 0, ""};
char g_wx_zip[6] = "";

static void wx_on_connect(void);   /* weather section below */

/* ---------------- stored + attempted credentials ---------------- */
static char stored_ssid[33] = "";
static char stored_pass[65] = "";
static char att_ssid[33] = "";
static char att_pass[65] = "";
static bool have_stored = false;

static Preferences netprefs;

static void store_credentials(const char *ssid, const char *pass) {
  if (netprefs.begin("netcfg", false)) {
    netprefs.putString("ssid", ssid);
    netprefs.putString("pass", pass);
    netprefs.end();
  }
  snprintf(stored_ssid, sizeof(stored_ssid), "%s", ssid);
  snprintf(stored_pass, sizeof(stored_pass), "%s", pass);
  have_stored = true;
  Serial.printf("[net] credentials stored for \"%s\"\n", ssid);
}

/* ---------------- connect bookkeeping ---------------- */
static uint32_t conn_t0 = 0;          /* attempt start (millis) */
static bool     conn_active = false;  /* an attempt is in flight */
static bool     fb_pending = false;   /* silent fallback to the
                                       * stored pair is scheduled */
static uint32_t fb_at = 0;
static bool     fb_active = false;    /* fallback attempt running */
static uint32_t fb_t0 = 0;
static uint32_t lost_since = 0;       /* CONNECTED but link down
                                       * since this millis, 0 = up */

/* Last STA-disconnected reason from the WiFi event handler:
 * distinguishes a wrong password (auth failure) from a network
 * that simply is not there. */
static volatile int last_disc_reason = 0;
static void on_wifi_event(WiFiEvent_t ev, WiFiEventInfo_t info) {
  if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
    last_disc_reason = info.wifi_sta_disconnected.reason;
}

static void begin_attempt(const char *ssid, const char *pass) {
  snprintf(att_ssid, sizeof(att_ssid), "%s", ssid);
  snprintf(att_pass, sizeof(att_pass), "%s", pass);
  last_disc_reason = 0;
  if (pass && pass[0]) WiFi.begin(ssid, pass);
  else WiFi.begin(ssid);
  conn_t0 = millis();
  conn_active = true;
}

static void connect_succeeded(void) {
  conn_active = false;
  fb_pending = false;
  fb_active = false;
  lost_since = 0;
  g_wifi_err[0] = 0;
  snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", att_ssid);
  g_wifi_state = WIFI_UI_CONNECTED;
  /* Store on success only (see the file header). The boot /
   * fallback attempts carry the stored pair itself, so this
   * writes only when the pair actually changed. */
  if (!have_stored || strcmp(att_ssid, stored_ssid) != 0 ||
      strcmp(att_pass, stored_pass) != 0)
    store_credentials(att_ssid, att_pass);
  Serial.printf("[net] connected to \"%s\"\n", att_ssid);
  wx_on_connect();
}

static void connect_failed(const char *why) {
  conn_active = false;
  snprintf(g_wifi_err, sizeof(g_wifi_err), "%s", why);
  g_wifi_state = WIFI_UI_FAILED;
  Serial.printf("[net] connect to \"%s\" failed: %s\n", att_ssid, why);
  /* If the user just mistyped a password for some OTHER
   * network, the panel lost the working connection too
   * (WiFi.begin drops it). Silently restore the stored pair
   * once, after a short pause; the FAILED state (and its
   * error text) stays on screen meanwhile, and clears only
   * if the restore actually lands. */
  if (have_stored && strcmp(att_ssid, stored_ssid) != 0) {
    fb_pending = true;
    fb_at = millis() + 3000;
  }
}

static const char *failure_text(void) {
  int st = WiFi.status();
  if (last_disc_reason == 201 || st == WL_NO_SSID_AVAIL)
    return "Network not found";
  if (last_disc_reason == 202 || last_disc_reason == 15 ||
      last_disc_reason == 2 || st == WL_CONNECT_FAILED)
    return "Wrong password";
  return "Connection timed out";
}

/* ---------------- weather ----------------
 * Open-Meteo, free and key-less. Two short HTTPS GETs per
 * cycle: geocoding (ZIP -> coordinates + place name, cached
 * per ZIP in RAM) and the forecast (current + today's
 * high/low). A cycle is due on connect, on ZIP change, and
 * every 30 min while connected; a failed attempt keeps the
 * last good data and retries on the next cycle.
 *
 * The GETs are BLOCKING (TLS handshake + body read, up to
 * the HTTP timeout), so they must never run inside
 * net_loop(): net_loop rides the Arduino loop task, the same
 * task that runs lv_timer_handler. PR #19 ran the cycle
 * inline, due the moment a connect succeeded — seconds after
 * the user landed back on the Wi-Fi screen from the password
 * screen. For the length of the fetch the UI froze (taps in
 * the freeze were delivered late, wherever the finger had
 * moved to), and a slow response could overrun the loop
 * task's watchdog and reset the panel to the main screen —
 * the bench's "the Wi-Fi screen throws me out after ~2 s"
 * (2026-12-09). The cycle now runs in a small task of its
 * own on core 0; net_loop only raises the request and
 * collects the published result, so no radio state change
 * can stall or reset the UI. If the task cannot be created
 * (heap), the fallback runs the cycle inline with the HTTP
 * timeout cut to 4 s: bounded under the watchdog — at worst
 * a shorter freeze, never a reset.
 *
 * PR #20's task still crashed the panel on the bench (black
 * screen -> reboot -> main screen): the fetch ran a TLS
 * handshake CONCURRENTLY with the scan that entering the
 * Wi-Fi screen triggers — nothing gated the two radio jobs
 * (audit: WIFI-CRASH-AUDIT-2026-12-09.md, candidate 1). The
 * radio discipline in the file header now serialises them:
 * a fetch is issued only from the connected-idle state, and
 * a queued scan/connect makes the task yield at its own
 * checkpoints. The task also got a 16 KB stack (TLS call
 * chains are deep) and reports its stack high-water mark in
 * the "[net] weather:" line, so the bench measures the
 * margin instead of guessing it. */
static bool     wx_due = false;
static uint32_t wx_last_attempt = 0;

/* One fetch cycle (geocode if the ZIP is new to the cache,
 * then the forecast), shared by the task and the fallback.
 * The geocode cache travels with the caller, so the two
 * paths never share state. Fills *out (place included) and
 * returns true only when the forecast parsed. */
struct WxCache { char zip[6]; double lat, lon; char place[48]; };
static bool wx_fetch_cycle(const char *zip, WxCache *cache,
                           WeatherData *out, int timeout_ms);

/* Fetch-task handoff: single producer / single consumer,
 * plain flags in the style of this file's other globals. */
static volatile bool wx_req = false;      /* loop -> task: run a cycle */
static char          wx_req_zip[6] = "";  /* ZIP snapshot for the cycle */
static volatile bool wx_done = false;     /* task -> loop: cycle over */
static volatile bool wx_done_ok = false;  /* the cycle produced data */
static WeatherData   wx_done_data;        /* valid when wx_done_ok */
static bool          wx_inflight = false; /* a cycle is out (loop side) */
static TaskHandle_t  wx_task = nullptr;
static bool          wx_task_failed = false;
static WxCache       wx_fb_cache = {"", 0.0, 0.0, ""};  /* fallback cache */

/* Radio discipline: loop -> task "a scan/connect wants the
 * radio — yield at your next checkpoint". Set only together
 * with a queued pending job (see the commands section), and
 * cleared when the next cycle is issued. The task checks it
 * before starting a cycle and between the cycle's two GETs;
 * a TLS session is never torn down from the side. */
static volatile bool wx_yield = false;

static void wx_task_fn(void *arg) {
  (void)arg;
  static WxCache cache = {"", 0.0, 0.0, ""};
  for (;;) {
    if (!wx_req) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }
    char zip[6];
    snprintf(zip, sizeof(zip), "%s", wx_req_zip);
    wx_req = false;
    if (wx_yield) {
      /* Checkpoint 1 (before the cycle): a priority radio
       * job is queued behind this fetch — skip the cycle
       * entirely and hand the radio over at once. */
      Serial.printf("[net] weather cycle skipped: radio wanted\n");
      wx_done_ok = false;
      wx_done = true;
      continue;
    }
    WeatherData out;
    memset(&out, 0, sizeof(out));
    bool ok = wx_fetch_cycle(zip, &cache, &out, 10000);
    if (ok) wx_done_data = out;
    wx_done_ok = ok;
    wx_done = true;   /* the flag goes last: the data is final */
  }
}

static void wx_on_connect(void) { wx_due = true; }

void net_set_zip(const char *zip) {
  char z[6];
  snprintf(z, sizeof(z), "%s", zip ? zip : "");
  if (strcmp(z, g_wx_zip) == 0) return;
  snprintf(g_wx_zip, sizeof(g_wx_zip), "%s", z);
  if (netprefs.begin("netcfg", false)) {
    netprefs.putString("zip", g_wx_zip);
    netprefs.end();
  }
  Serial.printf("[net] ZIP set to %s\n", g_wx_zip);
  wx_due = true;   /* refetch; the geocode cache keys on the ZIP */
}

/* TLS without certificate verification — acceptable HERE and
 * only here: the weather request carries no credentials and
 * its response is public data displayed as numbers. Never use
 * setInsecure() for anything that carries the Wi-Fi password
 * or any other secret; the password never leaves the panel. */
static bool http_get(const char *url, String &body, int timeout_ms) {
  WiFiClientSecure client;
  client.setInsecure();   /* weather only — see the note above */
  client.setTimeout(timeout_ms / 1000 + 1);
  HTTPClient http;
  http.setTimeout(timeout_ms);
  if (!http.begin(client, url)) return false;
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("[net] GET failed: HTTP %d\n", code);
    http.end();
    return false;
  }
  body = http.getString();
  http.end();
  return true;
}

/* Small hand-rolled extractors: the two responses are tiny and
 * their shape is fixed by the query, so a full JSON parser
 * would be dead weight. Each finds "key" and parses the value
 * right after it, optionally starting the search at a section
 * marker (the forecast body repeats field names across
 * sections: current first, then daily). */
static bool json_num(const char *json, const char *from, const char *key, double *out) {
  const char *base = from ? strstr(json, from) : json;
  if (!base) return false;
  char pat[40];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(base, pat);
  if (!p) return false;
  *out = strtod(p + strlen(pat), nullptr);
  return true;
}
static bool json_arr_num(const char *json, const char *key, double *out) {
  char pat[40];
  snprintf(pat, sizeof(pat), "\"%s\":[", key);
  const char *p = strstr(json, pat);
  if (!p) return false;
  *out = strtod(p + strlen(pat), nullptr);
  return true;
}
static bool json_str(const char *json, const char *key, char *out, size_t outsz) {
  char pat[40];
  snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char *p = strstr(json, pat);
  if (!p) return false;
  p += strlen(pat);
  size_t n = 0;
  while (*p && *p != '"' && n + 1 < outsz) out[n++] = *p++;
  out[n] = 0;
  return n > 0;
}

static bool wx_fetch_cycle(const char *zip, WxCache *cache,
                           WeatherData *out, int timeout_ms) {
  char url[288];
  if (strcmp(cache->zip, zip) != 0) {
    /* geocoding: postal-code search, first result wins */
    snprintf(url, sizeof(url),
             "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=en&format=json",
             zip);
    String body;
    if (!http_get(url, body, timeout_ms)) return false;
    double lat, lon;
    char name[24], admin1[20];
    if (!json_num(body.c_str(), "\"results\"", "latitude", &lat) ||
        !json_num(body.c_str(), "\"results\"", "longitude", &lon) ||
        !json_str(body.c_str(), "name", name, sizeof(name))) {
      Serial.printf("[net] geocode: no result for ZIP %s\n", zip);
      return false;
    }
    if (!json_str(body.c_str(), "admin1", admin1, sizeof(admin1)))
      admin1[0] = 0;
    cache->lat = lat;
    cache->lon = lon;
    snprintf(cache->zip, sizeof(cache->zip), "%s", zip);
    if (admin1[0]) snprintf(cache->place, sizeof(cache->place), "%s, %s", name, admin1);
    else snprintf(cache->place, sizeof(cache->place), "%s", name);
  }
  /* Checkpoint 2 (between the two GETs): a queued scan or
   * connect takes the radio now. The geocode result stays in
   * the cache, so the next cycle goes straight to the
   * forecast. (On the inline-fallback path this flag cannot
   * be set mid-pass — the requests ride the same task — so
   * the check is a no-op there.) */
  if (wx_yield) {
    Serial.printf("[net] weather cycle yielded the radio\n");
    return false;
  }
  snprintf(out->place, sizeof(out->place), "%s", cache->place);
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,weather_code"
           "&daily=temperature_2m_max,temperature_2m_min"
           "&temperature_unit=fahrenheit&timezone=auto&forecast_days=1",
           cache->lat, cache->lon);
  String body;
  if (!http_get(url, body, timeout_ms)) return false;
  double t, hi, lo, code;
  if (!json_num(body.c_str(), "\"current\":{", "temperature_2m", &t) ||
      !json_num(body.c_str(), "\"current\":{", "weather_code", &code) ||
      !json_arr_num(body.c_str(), "temperature_2m_max", &hi) ||
      !json_arr_num(body.c_str(), "temperature_2m_min", &lo)) {
    Serial.printf("[net] forecast: unparseable body\n");
    return false;
  }
  out->temp_f = (float)t;
  out->hi_f = (int)lround(hi);
  out->lo_f = (int)lround(lo);
  out->code = (int)code;
  out->has = true;
  /* The fetch task reports its stack high-water mark (the
   * least free stack seen since the task started, in the
   * units uxTaskGetStackHighWaterMark returns) so the bench
   * measures the TLS margin. The inline fallback runs in the
   * loop task — not the fetch task — and omits it. */
  unsigned hwm = 0;
  if (wx_task && xTaskGetCurrentTaskHandle() == wx_task)
    hwm = (unsigned)uxTaskGetStackHighWaterMark(nullptr);
  if (hwm)
    Serial.printf("[net] weather: %s %.0f F, code %d, hi %d lo %d, stack hwm %u\n",
                  out->place, (double)out->temp_f, out->code, out->hi_f,
                  out->lo_f, hwm);
  else
    Serial.printf("[net] weather: %s %.0f F, code %d, hi %d lo %d\n",
                  out->place, (double)out->temp_f, out->code, out->hi_f,
                  out->lo_f);
  return true;
}

const char *wx_condition_text(int code) {
  /* WMO weather codes, grouped to the panel's words. */
  if (code == 0) return "Clear";
  if (code == 1 || code == 2) return "Partly cloudy";
  if (code == 3) return "Cloudy";
  if (code == 45 || code == 48) return "Fog";
  if (code >= 51 && code <= 57) return "Drizzle";
  if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "Rain";
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Snow";
  if (code >= 95) return "Thunderstorm";
  return "Cloudy";
}

/* ---------------- commands ---------------- */
static int scan_target = WIFI_UI_LIST;   /* where a finished
                                          * scan lands */

/* Radio discipline, request side: a scan/connect requested
 * while a weather fetch holds the radio is QUEUED here (the
 * latest request wins) and the fetch is asked to yield via
 * wx_yield; net_loop launches the queued job the moment the
 * cycle ends. The UI state moves to SCANNING / CONNECTING at
 * request time — from the user's side the job is in flight,
 * it just starts a few seconds late in that rare overlap. */
enum PendingJob { PJ_NONE, PJ_SCAN, PJ_CONNECT };
static PendingJob pending_job = PJ_NONE;
static char pend_ssid[33] = "";
static char pend_pass[65] = "";
static bool scan_launched = false;   /* scanNetworks() has
                                      * actually been called
                                      * for the current
                                      * SCANNING state */

void net_request_scan(void) {
  int st = g_wifi_state;
  if (st == WIFI_UI_SCANNING || st == WIFI_UI_CONNECTING) return;
  g_wifi_err[0] = 0;
  scan_target = (WiFi.status() == WL_CONNECTED) ? WIFI_UI_CONNECTED_LIST
                                                : WIFI_UI_LIST;
  scan_launched = false;
  pending_job = PJ_SCAN;
  if (wx_inflight) wx_yield = true;
  g_wifi_state = WIFI_UI_SCANNING;
  Serial.printf("[net] scan requested%s\n",
                wx_inflight ? " (queued behind the weather fetch)" : "");
}

void net_request_connect(const char *ssid, const char *pass) {
  if (!ssid || !ssid[0]) return;
  fb_pending = false;
  fb_active = false;
  g_wifi_err[0] = 0;
  if (wx_inflight) {
    snprintf(pend_ssid, sizeof(pend_ssid), "%s", ssid);
    snprintf(pend_pass, sizeof(pend_pass), "%s", pass ? pass : "");
    pending_job = PJ_CONNECT;
    wx_yield = true;
    g_wifi_state = WIFI_UI_CONNECTING;
    Serial.printf("[net] connect to \"%s\" queued behind the weather fetch\n",
                  ssid);
    return;
  }
  pending_job = PJ_NONE;   /* a live connect supersedes a queued scan */
  begin_attempt(ssid, pass ? pass : "");
  g_wifi_state = WIFI_UI_CONNECTING;
  Serial.printf("[net] connecting to \"%s\"...\n", ssid);
}

/* ---------------- lifecycle ---------------- */
void net_init(void) {
  if (netprefs.begin("netcfg", true)) {
    String s = netprefs.getString("ssid", "");
    String p = netprefs.getString("pass", "");
    String z = netprefs.getString("zip", "");
    snprintf(stored_ssid, sizeof(stored_ssid), "%s", s.c_str());
    snprintf(stored_pass, sizeof(stored_pass), "%s", p.c_str());
    snprintf(g_wx_zip, sizeof(g_wx_zip), "%.5s", z.c_str());
    netprefs.end();
  }
  have_stored = stored_ssid[0] != 0;
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);   /* credentials are ours (netcfg) */
  WiFi.onEvent(on_wifi_event);
  if (have_stored) {
    Serial.printf("[net] auto-connect to stored \"%s\"\n", stored_ssid);
    begin_attempt(stored_ssid, stored_pass);
    g_wifi_state = WIFI_UI_CONNECTING;
  } else {
    Serial.printf("[net] no stored network; idle\n");
  }
  if (g_wx_zip[0]) Serial.printf("[net] ZIP %s\n", g_wx_zip);
}

void net_loop(void) {
  uint32_t now = millis();
  int st = g_wifi_state;

  /* --- collect a finished weather cycle FIRST: several
   * blocks below return early, and a queued radio job waits
   * on wx_inflight clearing, which happens only here --- */
  if (wx_done) {
    wx_done = false;
    wx_inflight = false;
    if (wx_done_ok) g_wx = wx_done_data;
  }

  /* --- launch a connect queued behind the fetch --- */
  if (pending_job == PJ_CONNECT && !wx_inflight) {
    pending_job = PJ_NONE;
    begin_attempt(pend_ssid, pend_pass);
    Serial.printf("[net] connecting to \"%s\"...\n", pend_ssid);
    st = g_wifi_state;
  }

  /* --- scan: launch (once the radio is free) + completion --- */
  if (st == WIFI_UI_SCANNING) {
    if (!scan_launched) {
      if (wx_inflight) return;   /* the fetch still holds the radio */
      if (pending_job == PJ_SCAN) pending_job = PJ_NONE;
      WiFi.scanDelete();
      int r = WiFi.scanNetworks(true, false);   /* async, hide hidden */
      if (r == WIFI_SCAN_RUNNING || r >= 0) {
        scan_launched = true;
        Serial.printf("[net] scan started\n");
      } else {
        Serial.printf("[net] scan failed to start (%d)\n", r);
        g_scan_count = 0;
        g_scan_gen = g_scan_gen + 1;
        g_wifi_state = (scan_target == WIFI_UI_CONNECTED_LIST)
                           ? WIFI_UI_CONNECTED : WIFI_UI_IDLE;
      }
      return;
    }
    int r = WiFi.scanComplete();
    if (r >= 0) {
      int n = r < WIFI_SCAN_MAX ? r : WIFI_SCAN_MAX;
      for (int i = 0; i < n; i++) {
        snprintf(g_scan[i].ssid, sizeof(g_scan[i].ssid), "%s", WiFi.SSID(i).c_str());
        g_scan[i].rssi = WiFi.RSSI(i);
        g_scan[i].secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
      }
      g_scan_count = n;
      g_scan_gen = g_scan_gen + 1;   /* volatile: no ++ */
      WiFi.scanDelete();
      g_wifi_state = scan_target;
      Serial.printf("[net] scan done: %d networks\n", n);
    } else if (r == WIFI_SCAN_FAILED) {
      g_scan_count = 0;
      g_scan_gen = g_scan_gen + 1;   /* volatile: no ++ */
      g_wifi_state = (scan_target == WIFI_UI_CONNECTED_LIST)
                         ? WIFI_UI_CONNECTED : WIFI_UI_IDLE;
      Serial.printf("[net] scan failed\n");
    }
    return;   /* one radio job per pass is enough */
  }

  /* --- connect attempt in flight --- */
  if (conn_active) {
    if (WiFi.status() == WL_CONNECTED) { connect_succeeded(); return; }
    if (now - conn_t0 >= 15000) connect_failed(failure_text());
    return;
  }

  /* --- silent fallback to the stored pair --- */
  if (fb_pending && (int32_t)(now - fb_at) >= 0) {
    if (wx_inflight) return;   /* radio discipline: wait for the fetch */
    fb_pending = false;
    last_disc_reason = 0;
    if (stored_pass[0]) WiFi.begin(stored_ssid, stored_pass);
    else WiFi.begin(stored_ssid);
    fb_active = true;
    fb_t0 = now;
    Serial.printf("[net] restoring stored \"%s\"\n", stored_ssid);
    return;
  }
  if (fb_active) {
    if (WiFi.status() == WL_CONNECTED) {
      snprintf(att_ssid, sizeof(att_ssid), "%s", stored_ssid);
      connect_succeeded();
    } else if (now - fb_t0 >= 15000) {
      fb_active = false;   /* stay FAILED; the error stands */
      Serial.printf("[net] restore failed; staying unconnected\n");
    }
    return;
  }

  /* --- link supervision + facts while connected --- */
  if (st == WIFI_UI_CONNECTED || st == WIFI_UI_CONNECTED_LIST) {
    if (WiFi.status() == WL_CONNECTED) {
      lost_since = 0;
      g_wifi_rssi = WiFi.RSSI();
      char ip[16];
      snprintf(ip, sizeof(ip), "%s", WiFi.localIP().toString().c_str());
      if (strcmp(ip, g_wifi_ip) != 0)
        snprintf(g_wifi_ip, sizeof(g_wifi_ip), "%s", ip);
    } else {
      if (!lost_since) lost_since = now;
      if (now - lost_since >= 5000 && have_stored) {
        /* the router blinked: one auto-reconnect with the
         * stored pair; its failure lands in FAILED below via
         * the normal attempt path. Radio discipline: if a
         * weather fetch holds the radio (the link dropped
         * under it), the reconnect queues behind it like any
         * other connect. */
        Serial.printf("[net] link lost; reconnecting\n");
        if (wx_inflight) {
          snprintf(pend_ssid, sizeof(pend_ssid), "%s", stored_ssid);
          snprintf(pend_pass, sizeof(pend_pass), "%s", stored_pass);
          pending_job = PJ_CONNECT;
          wx_yield = true;
        } else {
          begin_attempt(stored_ssid, stored_pass);
        }
        g_wifi_state = WIFI_UI_CONNECTING;
      }
      return;
    }
  }

  /* --- weather cadence (the fetch itself runs in its own
   * task — see the weather section header; finished cycles
   * are collected at the top of this function, this side
   * only issues new ones). RADIO DISCIPLINE (owner rule,
   * 2026-12-09): a cycle is issued ONLY from the
   * connected-idle state — link up, no scan / connect /
   * restore in flight, no radio job queued, no cycle already
   * out. The 30-minute cadence is evaluated only here, i.e.
   * it counts connected time; while disconnected nothing
   * issues, nothing fires. --- */
  if ((g_wifi_state == WIFI_UI_CONNECTED ||
       g_wifi_state == WIFI_UI_CONNECTED_LIST) &&
      WiFi.status() == WL_CONNECTED &&
      !conn_active && !fb_active && !fb_pending &&
      pending_job == PJ_NONE && !wx_inflight &&
      g_wx_zip[0] &&
      (wx_due || now - wx_last_attempt >= 30UL * 60UL * 1000UL)) {
    wx_due = false;
    wx_yield = false;
    wx_last_attempt = now;
    snprintf(wx_req_zip, sizeof(wx_req_zip), "%s", g_wx_zip);
    wx_inflight = true;
    if (!wx_task && !wx_task_failed) {
      /* created lazily on the first cycle, so the stack is
       * only spent once weather is actually in use */
      if (xTaskCreatePinnedToCore(wx_task_fn, "wxfetch", 16384, nullptr,
                                  1, &wx_task, 0) != pdPASS) {
        wx_task = nullptr;
        wx_task_failed = true;
        Serial.printf("[net] weather task creation failed; inline fallback\n");
      }
    }
    if (wx_task) {
      wx_req = true;
    } else {
      /* inline fallback: the cycle runs here, bounded by the
       * 4 s HTTP timeout (see the weather section header) */
      WeatherData out;
      memset(&out, 0, sizeof(out));
      if (wx_fetch_cycle(wx_req_zip, &wx_fb_cache, &out, 4000)) g_wx = out;
      wx_inflight = false;
    }
  }
}
