/* Panel networking implementation — see net.h for the design.
 *
 * State machine, polled from loop() via net_loop(). Two jobs:
 * Wi-Fi provisioning (scan / connect, credentials in NVS only)
 * and the Open-Meteo weather fetch (ZIP -> geocode -> forecast,
 * every 30 min while connected).
 *
 * NVS: Preferences namespace "netcfg": blob "cred" (SSID and
 * password written together in ONE putBytes, so a power cut can
 * never leave a new SSID next to an old password) and "zip".
 * Older firmware kept separate "ssid"/"pass" keys; they are
 * read once and migrated to "cred" on the next successful
 * connect. The pair is written ONLY after a connect with it has
 * succeeded — a failed attempt never overwrites the stored
 * working pair — and the password is never printed to Serial.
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
#include <esp_event.h>
#include <esp_err.h>
#include <esp_wifi.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "wifi_ssid.h"
#include "weather_parse.h"
#include "net_timer.h"
#include "clock_fmt.h"
#include <esp_sntp.h>
#include <time.h>
#include <sys/time.h>
#include <atomic>

int g_wifi_state = WIFI_UI_IDLE;
bool g_wifi_connected = false;
char g_wifi_ssid[33] = "";
char g_wifi_ip[16] = "";
int  g_wifi_rssi = 0;
char g_wifi_err[48] = "";

ScanNet g_wifi_scan_list[WIFI_SCAN_MAX];
int g_scan_count = 0;
bool g_scan_failed = false;
uint32_t g_scan_gen = 0;

WeatherData g_wx = {false, 0.0f, 0, 0, 0, ""};
char g_wx_zip[6] = "";

static void wx_on_connect(void);   /* weather section below */

/* ---------------- stored + attempted credentials ---------------- */
static char stored_ssid[33] = "";
static char stored_pass[65] = "";
static char att_ssid[33] = "";
static char att_pass[65] = "";
static bool have_stored = false;
static bool stored_needs_save = false;  /* legacy keys or last write failed */

static Preferences netprefs;

struct CredBlob {
  uint8_t ver;
  char ssid[33];
  char pass[65];
};
static const uint8_t CRED_VER = 1;

static void store_credentials(const char *ssid, const char *pass) {
  CredBlob b;
  memset(&b, 0, sizeof(b));
  b.ver = CRED_VER;
  snprintf(b.ssid, sizeof(b.ssid), "%s", ssid);
  snprintf(b.pass, sizeof(b.pass), "%s", pass);
  bool ok = false;
  if (netprefs.begin("netcfg", false)) {
    ok = netprefs.putBytes("cred", &b, sizeof(b)) == sizeof(b);
    if (ok) {
      if (netprefs.isKey("ssid")) netprefs.remove("ssid");
      if (netprefs.isKey("pass")) netprefs.remove("pass");
    }
    netprefs.end();
  }
  /* The RAM copy follows the live connection either way, so the
   * silent fallback works for this session even if NVS failed. */
  snprintf(stored_ssid, sizeof(stored_ssid), "%s", b.ssid);
  snprintf(stored_pass, sizeof(stored_pass), "%s", b.pass);
  have_stored = true;
  stored_needs_save = !ok;
  if (ok) Serial.printf("[net] credentials stored for \"%s\"\n", b.ssid);
  else Serial.printf("[net] ERROR: credentials for \"%s\" NOT saved (NVS write failed)\n", b.ssid);
}

static void load_credentials(void) {
  stored_ssid[0] = stored_pass[0] = 0;
  stored_needs_save = false;
  CredBlob b;
  if (netprefs.isKey("cred") && netprefs.getBytesLength("cred") == sizeof(b) &&
      netprefs.getBytes("cred", &b, sizeof(b)) == sizeof(b) && b.ver == CRED_VER) {
    b.ssid[sizeof(b.ssid) - 1] = 0;
    b.pass[sizeof(b.pass) - 1] = 0;
    snprintf(stored_ssid, sizeof(stored_ssid), "%s", b.ssid);
    snprintf(stored_pass, sizeof(stored_pass), "%s", b.pass);
  } else if (netprefs.isKey("ssid")) {
    String ls = netprefs.getString("ssid", "");
    String lp = netprefs.isKey("pass") ? netprefs.getString("pass", "") : String();
    snprintf(stored_ssid, sizeof(stored_ssid), "%s", ls.c_str());
    snprintf(stored_pass, sizeof(stored_pass), "%s", lp.c_str());
    stored_needs_save = stored_ssid[0] != 0;
  }
  have_stored = stored_ssid[0] != 0;
}

/* ---------------- connect bookkeeping ---------------- */
enum class Attempt { None, Connect, Restore };
static Attempt attempt = Attempt::None;
static panel_net::Timer attempt_timer, restore_delay, disconnect_wait, link_loss;
static panel_net::Timer reconnect_delay;
static bool link_known = false;
static bool radio_ready = false;
static bool scan_requested = false;
static uint32_t last_rssi_at = 0;
static std::atomic<bool> ip_changed{false};

/* Last STA-disconnected reason from the WiFi event handler:
 * distinguishes a wrong password (auth failure) from a network
 * that simply is not there. */
static std::atomic<int> last_disc_reason{0};
static constexpr uint32_t SCAN_EVENT_PENDING = UINT32_MAX;
static std::atomic<uint32_t> scan_event_status{SCAN_EVENT_PENDING};
static esp_event_handler_instance_t scan_event_instance = nullptr;
static bool scan_event_registered = false;
static wifi_ap_record_t scan_records[WIFI_SCAN_MAX];

static void on_idf_scan_done(void *, esp_event_base_t, int32_t, void *event_data) {
  const auto *event = static_cast<const wifi_event_sta_scan_done_t *>(event_data);
  scan_event_status.store(event ? event->status : 1);
}

static void on_wifi_event(WiFiEvent_t ev, WiFiEventInfo_t info) {
  if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
    last_disc_reason.store(info.wifi_sta_disconnected.reason);
  else if (ev == ARDUINO_EVENT_WIFI_STA_GOT_IP)
    ip_changed.store(true);
}

static void read_link_facts(uint32_t now, bool initial) {
  if (initial || ip_changed.load()) {
    ip_changed.store(false);
    const IPAddress ip = WiFi.localIP();
    snprintf(g_wifi_ip, sizeof(g_wifi_ip), "%u.%u.%u.%u",
             (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3]);
  }
  if (initial || now - last_rssi_at >= 1000) {
    g_wifi_rssi = WiFi.RSSI();
    last_rssi_at = now;
  }
}

static void link_up(const char *ssid) {
  attempt = Attempt::None;
  restore_delay.clear();
  reconnect_delay.clear();
  link_loss.clear();
  link_known = g_wifi_connected = true;
  g_wifi_err[0] = 0;
  snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", ssid);
  read_link_facts(millis(), true);
  g_wifi_state = scan_requested ? WIFI_UI_SCANNING : WIFI_UI_CONNECTED;
  wx_on_connect();
}

static void connect_succeeded(void) {
  /* Store on success only (see the file header). The boot /
   * reconnect attempts carry the stored pair itself, so this
   * writes only when the pair changed (or still sits in the
   * legacy split keys). */
  if (!have_stored || stored_needs_save || strcmp(att_ssid, stored_ssid) != 0 ||
      strcmp(att_pass, stored_pass) != 0)
    store_credentials(att_ssid, att_pass);
  Serial.printf("[net] connected to \"%s\"\n", att_ssid);
  link_up(att_ssid);
}

/* Retry saving only the pair that actually worked, not att_pass
 * (which may still belong to a failed attempt). */
static void restore_succeeded(void) {
  if (stored_needs_save) store_credentials(stored_ssid, stored_pass);
  Serial.printf("[net] restored stored \"%s\"\n", stored_ssid);
  link_up(stored_ssid);
}

static void connect_failed(const char *why) {
  attempt = Attempt::None;
  snprintf(g_wifi_err, sizeof(g_wifi_err), "%s", why);
  g_wifi_state = WIFI_UI_FAILED;
  Serial.printf("[net] connect to \"%s\" failed: %s\n", att_ssid, why);
  /* If the user just mistyped a password for some OTHER
   * network, the panel lost the working connection too
   * while switching. Silently restore the stored pair
   * once, after a short pause; the FAILED state (and its
   * error text) stays on screen meanwhile, and clears only
   * if the restore actually lands. */
  if (have_stored && (strcmp(att_ssid, stored_ssid) != 0 ||
                      strcmp(att_pass, stored_pass) != 0)) {
    restore_delay.start(millis());
  } else if (have_stored) {
    reconnect_delay.start(millis());
  }
}

static const char *failure_text(void) {
  int st = WiFi.status();
  int reason = last_disc_reason.load();
  if (reason == WIFI_REASON_NO_AP_FOUND || st == WL_NO_SSID_AVAIL)
    return "Network not found";
  if (reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
      reason == WIFI_REASON_AUTH_EXPIRE)
    return "Wrong password";
  return "Connection timed out";
}


/* ---------------- clock (2026-12-11) ----------------
 * AUTO: SNTP against pool.ntp.org, resync hourly, started
 * only from the connected-idle state (same radio discipline
 * as weather) and stopped the moment a scan/connect wants
 * the radio or the link drops. The timezone comes from the
 * ZIP code: the geocode answer's IANA zone, persisted in
 * netcfg ("tz" + "tzoff" fixed-offset fallback) beside the
 * ZIP, so the one shared ZIP drives weather and timezone.
 * No ZIP -> no zone -> the clock stays invalid ("--:--"),
 * even if SNTP has synced UTC: showing UTC as local time
 * would be a wrong clock, not an unset one.
 * MANUAL: clock_apply_manual() sets the wall time directly.
 * It does not shift for DST and does not survive power loss
 * (no RTC battery discipline in this build) — the Time
 * screen's footnote says so. */
bool g_clock_valid = false;
char g_clock_tz[48] = "";
static bool clock_auto = true;
static bool clock_tz_known = false;
static long clock_tz_offset = 0;
static bool clock_has_tz_offset = false;
static bool clock_manual_set = false;
static bool clock_sntp_synced = false;
static bool clock_sntp_running = false;
static std::atomic<bool> clock_sync_event{false};

static void clock_revalidate(void) {
  g_clock_valid = clock_manual_set ||
                  (clock_tz_known && clock_sntp_synced);
}

/* Apply the stored zone to newlib (setenv TZ + tzset).
 * Table hit: full DST rules. Unknown IANA zone: fixed
 * offset from the forecast — correct until the next DST
 * transition, then an hour off until the zone is added to
 * clock_fmt.h (documented limitation). No zone at all:
 * UTC, and the clock stays invalid in Auto. A manual wall
 * time is re-anchored across the change so a ZIP edit
 * never shifts a hand-set clock. */
static void clock_apply_tz(void) {
  int keep_h = -1, keep_m = 0;
  if (clock_manual_set && !clock_auto) {
    time_t t = time(nullptr);
    struct tm lt;
    if (localtime_r(&t, &lt)) { keep_h = lt.tm_hour; keep_m = lt.tm_min; }
  }
  char posix[40];
  const char *tz = panel_clock::posix_tz_for_iana(g_clock_tz);
  if (!tz && clock_has_tz_offset &&
      panel_clock::fixed_offset_posix(clock_tz_offset, posix, sizeof(posix)))
    tz = posix;
  if (!tz) tz = "UTC0";
  setenv("TZ", tz, 1);
  tzset();
  Serial.printf("[clock] timezone %s -> TZ %s\n",
                g_clock_tz[0] ? g_clock_tz : "(none)", tz);
  if (keep_h >= 0) clock_apply_manual(keep_h, keep_m);
  clock_revalidate();
}

static void clock_store_tz(const char *iana, long offset, bool has_offset) {
  if (!iana || !iana[0]) return;
  bool changed = strcmp(iana, g_clock_tz) != 0 ||
                 has_offset != clock_has_tz_offset ||
                 (has_offset && offset != clock_tz_offset);
  snprintf(g_clock_tz, sizeof(g_clock_tz), "%s", iana);
  clock_tz_known = true;
  if (has_offset) {
    clock_tz_offset = offset;
    clock_has_tz_offset = true;
  }
  if (!changed) { clock_revalidate(); return; }
  bool saved = false;
  if (netprefs.begin("netcfg", false)) {
    saved = netprefs.putString("tz", g_clock_tz) == strlen(g_clock_tz);
    if (clock_has_tz_offset)
      saved = netprefs.putLong("tzoff", clock_tz_offset) && saved;
    netprefs.end();
  }
  if (!saved) Serial.printf("[clock] ERROR: timezone not saved (NVS write failed)\n");
  clock_apply_tz();
}

/* ZIP changed: the old zone belongs to the old ZIP. Drop it
 * until the next geocode cycle lands the new one — the same
 * honesty rule as clearing the forecast in net_set_zip(). */
static void clock_clear_tz(void) {
  if (!clock_tz_known && !g_clock_tz[0]) return;
  g_clock_tz[0] = 0;
  clock_tz_known = false;
  clock_has_tz_offset = false;
  if (netprefs.begin("netcfg", false)) {
    netprefs.remove("tz");
    netprefs.remove("tzoff");
    netprefs.end();
  }
  clock_apply_tz();
}

static void clock_on_sntp_sync(struct timeval *tv) {
  (void)tv;
  clock_sync_event.store(true);
}

/* SNTP gate, polled from net_loop(): run only in Auto while
 * Connected with no scan/connect/restore queued or flying.
 * Stopping is cheap and immediate, so a queued radio job
 * never shares the radio with an NTP exchange. */
static void clock_tick(bool connected, bool radio_busy) {
  if (clock_sync_event.exchange(false)) {
    clock_sntp_synced = true;
    clock_revalidate();
    time_t t = time(nullptr);
    struct tm lt;
    if (localtime_r(&t, &lt))
      Serial.printf("[clock] SNTP synced: %04d-%02d-%02d %02d:%02d local%s\n",
                    lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                    lt.tm_hour, lt.tm_min,
                    g_clock_valid ? "" : " (no ZIP timezone yet)");
  }
  bool want = clock_auto && connected && !radio_busy;
  if (want && !clock_sntp_running) {
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_set_sync_interval(60UL * 60UL * 1000UL);  /* hourly */
    sntp_set_time_sync_notification_cb(clock_on_sntp_sync);
    esp_sntp_init();
    clock_sntp_running = true;
    Serial.printf("[clock] SNTP started (pool.ntp.org, hourly)\n");
  } else if (!want && clock_sntp_running) {
    esp_sntp_stop();
    clock_sntp_running = false;
    Serial.printf("[clock] SNTP stopped\n");
  }
}

time_t clock_now(void) { return time(nullptr); }

void clock_set_source_auto(bool auto_mode) {
  if (clock_auto == auto_mode) return;
  clock_auto = auto_mode;
  Serial.printf("[clock] source -> %s\n", auto_mode ? "Auto (internet)" : "Manual");
  clock_revalidate();
}

void clock_apply_manual(int hour24, int minute) {
  time_t t = time(nullptr);
  struct tm lt;
  if (!localtime_r(&t, &lt) || lt.tm_year < 120) {
    /* No sane date yet (never synced): anchor on a plain
     * mid-year date; only the wall time is displayed. */
    memset(&lt, 0, sizeof(lt));
    lt.tm_year = 126;   /* 2026 */
    lt.tm_mon = 5;      /* June */
    lt.tm_mday = 15;
  }
  lt.tm_hour = hour24;
  lt.tm_min = minute;
  lt.tm_sec = 0;
  lt.tm_isdst = -1;
  time_t epoch = mktime(&lt);
  if (epoch < 0) return;
  struct timeval tv = {epoch, 0};
  settimeofday(&tv, nullptr);
  clock_manual_set = true;
  clock_revalidate();
  Serial.printf("[clock] manual time set %02d:%02d\n", hour24, minute);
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
 * (heap) there is NO inline fallback any more (a blocking TLS
 * fetch on the UI task is exactly the freeze above): the
 * cycle is retried a minute later.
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

static panel_net::Timer wx_backoff;

/* One fetch cycle (geocode if the ZIP is new to the cache, then
 * the forecast). Fills *out (place included) and returns true only
 * when the forecast parsed and passed the plausibility checks.
 * *yielded reports a checkpoint hand-over of the radio. */
struct WxCache { char zip[6]; panel_wx::Place place; };
static bool wx_fetch_cycle(const char *zip, WxCache *cache,
                           WeatherData *out, int timeout_ms, bool *yielded,
                           char *tz_out, long *tzoff_out, bool *has_tzoff_out);

/* Fetch-task mailbox. Every field is read and written under
 * wx_mux (the task runs on core 0, the loop on core 1: plain
 * volatile flags gave no ordering for the multi-byte payload).
 * The loop wakes the task with a task notification instead of
 * the old 50 ms polling. */
static portMUX_TYPE  wx_mux = portMUX_INITIALIZER_UNLOCKED;
static char          wx_req_zip[6] = "";  /* loop -> task: ZIP of the cycle */
static bool          wx_done = false;     /* task -> loop: cycle over */
static bool          wx_done_ok = false;  /* the cycle produced data */
static bool          wx_done_yielded = false;
static char          wx_done_zip[6] = ""; /* ZIP the result belongs to */
static WeatherData   wx_done_data;        /* valid when wx_done_ok */
static char          wx_done_tz[48] = ""; /* IANA zone of the cycle's ZIP */
static long          wx_done_tzoff = 0;
static bool          wx_done_has_tzoff = false;
static bool          wx_inflight = false; /* a cycle is out (loop side only) */
static TaskHandle_t  wx_task = nullptr;

/* Radio discipline: loop -> task "a scan/connect wants the
 * radio — yield at your next checkpoint". Set only together
 * with a queued pending job (see the commands section), and
 * cleared when the next cycle is issued. The task checks it
 * before starting a cycle and between the cycle's two GETs;
 * a TLS session is never torn down from the side. */
static std::atomic<bool> wx_yield{false};

static void wx_task_fn(void *arg) {
  (void)arg;
  static WxCache cache{};
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    char zip[6];
    portENTER_CRITICAL(&wx_mux);
    memcpy(zip, wx_req_zip, sizeof(zip));
    portEXIT_CRITICAL(&wx_mux);
    zip[sizeof(zip) - 1] = 0;
    WeatherData out;
    memset(&out, 0, sizeof(out));
    bool ok = false, yielded = false;
    char tz[48] = "";
    long tzoff = 0;
    bool has_tzoff = false;
    if (wx_yield) {
      /* Checkpoint 1 (before the cycle): a priority radio
       * job is queued behind this fetch — skip the cycle
       * entirely and hand the radio over at once. */
      Serial.printf("[net] weather cycle skipped: radio wanted\n");
      yielded = true;
    } else {
      ok = wx_fetch_cycle(zip, &cache, &out, 10000, &yielded,
                          tz, &tzoff, &has_tzoff);
    }
    portENTER_CRITICAL(&wx_mux);
    if (ok) {
      wx_done_data = out;
      memcpy(wx_done_tz, tz, sizeof(wx_done_tz));
      wx_done_tzoff = tzoff;
      wx_done_has_tzoff = has_tzoff;
    }
    memcpy(wx_done_zip, zip, sizeof(wx_done_zip));
    wx_done_ok = ok;
    wx_done_yielded = yielded;
    wx_done = true;
    portEXIT_CRITICAL(&wx_mux);
  }
}

static void wx_on_connect(void) { wx_due = true; }

void net_set_zip(const char *zip) {
  if (zip && zip[0] && (strlen(zip) != 5 || strspn(zip, "0123456789") != 5)) {
    Serial.printf("[net] ZIP ignored: expected five digits\n");
    return;
  }
  char z[6];
  snprintf(z, sizeof(z), "%s", zip ? zip : "");
  if (strcmp(z, g_wx_zip) == 0) return;
  snprintf(g_wx_zip, sizeof(g_wx_zip), "%s", z);
  g_wx = {};   /* A visible forecast must belong to this ZIP. */
  clock_clear_tz();  /* and so must the timezone (one shared ZIP) */
  bool saved = false;
  if (netprefs.begin("netcfg", false)) {
    saved = netprefs.putString("zip", g_wx_zip) == strlen(g_wx_zip) || !g_wx_zip[0];
    netprefs.end();
  }
  if (!saved) Serial.printf("[net] ERROR: ZIP not saved (NVS write failed)\n");
  Serial.printf("[net] ZIP set to %s\n", g_wx_zip);
  wx_due = true;   /* refetch; the geocode cache keys on the ZIP */
}

/* TLS without certificate verification — acceptable HERE and
 * only here: the weather request carries no credentials and
 * its response is public data displayed as numbers. Never use
 * setInsecure() for anything that carries the Wi-Fi password
 * or any other secret; the password never leaves the panel. */
/* Body sink with a hard cap: writeToStream() stops (error
 * HTTPC_ERROR_STREAM_WRITE) once the cap is hit, so a hostile or
 * broken response can never grow the heap the way getString()
 * did (review P2). The buffer stays NUL-terminated. */
class BoundedSink : public Stream {
 public:
  BoundedSink(char *buf, size_t cap) : buf_(buf), cap_(cap) { buf_[0] = 0; }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *b, size_t n) override {
    if (len_ + n + 1 > cap_) { overflow_ = true; return 0; }
    memcpy(buf_ + len_, b, n);
    len_ += n;
    buf_[len_] = 0;
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  bool overflow() const { return overflow_; }
  size_t length() const { return len_; }

 private:
  char *buf_;
  size_t cap_;
  size_t len_ = 0;
  bool overflow_ = false;
};

/* Both Open-Meteo bodies are ~0.5-1.5 KB; 8 KB is generous.
 * Used only by the fetch task (one cycle at a time), so a
 * static buffer: no per-fetch heap churn. */
static char wx_body[8192];

static size_t http_get(const char *url, char *body, size_t cap, int timeout_ms) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("[net] weather GET skipped: link down\n");
    return 0;
  }
  WiFiClientSecure client;
  client.setInsecure();   /* weather only — see the note above */
  client.setHandshakeTimeout((timeout_ms + 999) / 1000);
  HTTPClient http;
  http.setConnectTimeout(timeout_ms);
  http.setTimeout(timeout_ms);
  if (!http.begin(client, url)) {
    Serial.printf("[net] weather GET setup failed\n");
    return 0;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.printf("[net] GET failed: HTTP %d\n", code);
    http.end();
    return 0;
  }
  int size = http.getSize();   /* -1 when chunked / unknown */
  if (size >= 0 && (size_t)size + 1 > cap) {
    Serial.printf("[net] GET refused: body %d bytes > %u\n", size, (unsigned)(cap - 1));
    http.end();
    return 0;
  }
  BoundedSink sink(body, cap);
  int n = http.writeToStream(&sink);
  http.end();
  if (n <= 0 || sink.overflow() || (size >= 0 && n != size)) {
    Serial.printf("[net] GET body failed: %d%s\n", n, sink.overflow() ? " (over cap)" : "");
    return 0;
  }
  return sink.length();
}

static bool wx_fetch_cycle(const char *zip, WxCache *cache,
                           WeatherData *out, int timeout_ms, bool *yielded,
                           char *tz_out, long *tzoff_out, bool *has_tzoff_out) {
  char url[288];
  if (strcmp(cache->zip, zip) != 0) {
    /* geocoding: postal-code search, first result wins */
    snprintf(url, sizeof(url),
             "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=en&format=json",
             zip);
    size_t length = http_get(url, wx_body, sizeof(wx_body), timeout_ms);
    if (!length) return false;
    if (!panel_wx::geocode(wx_body, length, cache->place)) {
      Serial.printf("[net] geocode: no valid result for ZIP %s\n", zip);
      return false;
    }
    snprintf(cache->zip, sizeof(cache->zip), "%s", zip);
  }
  /* Checkpoint 2 (between the two GETs): a queued scan or
   * connect takes the radio now. The geocode result stays in
   * the cache, so the next cycle goes straight to the
   * forecast. */
  if (wx_yield) {
    Serial.printf("[net] weather cycle yielded the radio\n");
    *yielded = true;
    return false;
  }
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,weather_code"
           "&daily=temperature_2m_max,temperature_2m_min"
           "&temperature_unit=fahrenheit&timezone=auto&forecast_days=1",
           cache->place.lat, cache->place.lon);
  size_t length = http_get(url, wx_body, sizeof(wx_body), timeout_ms);
  if (!length) return false;
  panel_wx::Forecast data;
  if (!panel_wx::forecast(wx_body, length, data)) {
    Serial.printf("[net] forecast: malformed body or invalid values\n");
    return false;
  }
  snprintf(tz_out, 48, "%s", cache->place.tz);
  *tzoff_out = data.utc_offset;
  *has_tzoff_out = data.has_utc_offset;
  snprintf(out->place, sizeof(out->place), "%s", cache->place.name);
  out->temp_f = (float)data.temp_f;
  out->hi_f = (int)lround(data.hi_f);
  out->lo_f = (int)lround(data.lo_f);
  out->code = data.code;
  out->has = true;
  /* The fetch task reports its stack high-water mark (the
   * least free stack seen since the task started, in the
   * units uxTaskGetStackHighWaterMark returns) so the bench
   * measures the TLS margin. */
  Serial.printf("[net] weather: %s %.0f F, code %d, hi %d lo %d, stack hwm %u\n",
                out->place, (double)out->temp_f, out->code, out->hi_f,
                out->lo_f, (unsigned)uxTaskGetStackHighWaterMark(nullptr));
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

/* ---------------- commands ----------------
 * Radio discipline, request side: ONE radio job at a time —
 * weather fetch, scan, connect, silent restore. A request that
 * finds the radio busy is queued and
 * net_loop launches it the moment the radio frees up; a fetch
 * in flight is asked to yield via wx_yield. The UI state moves
 * to SCANNING / CONNECTING at request time — from the user's
 * side the job is in flight, it just starts a little late.
 * Where a finished scan lands (LIST / CONNECTED_LIST) is
 * decided when it finishes, from the link state at that time. */
static bool connect_requested = false;
static char pend_ssid[33] = "";
static char pend_pass[65] = "";
static bool scan_launched = false;   /* driver scan running */
static bool scan_stopping = false;
static uint32_t scan_started_at = 0;

void net_request_scan(void) {
  g_wifi_state = WIFI_UI_SCANNING;
  if (scan_launched || scan_requested) return;
  scan_requested = true;
  if (wx_inflight) wx_yield = true;
}

void net_request_connect(const char *ssid, const char *pass) {
  if (!ssid || !ssid[0] || strlen(ssid) >= sizeof(pend_ssid) ||
      (pass && strlen(pass) >= sizeof(pend_pass))) {
    Serial.printf("[net] connect request rejected: invalid credential length\n");
    snprintf(g_wifi_err, sizeof(g_wifi_err), "Invalid network credentials");
    g_wifi_state = WIFI_UI_FAILED;
    return;
  }
  restore_delay.clear();
  reconnect_delay.clear();
  g_wifi_err[0] = 0;
  g_wifi_state = WIFI_UI_CONNECTING;
  snprintf(pend_ssid, sizeof(pend_ssid), "%s", ssid);
  snprintf(pend_pass, sizeof(pend_pass), "%s", pass ? pass : "");
  connect_requested = true;
  if (wx_inflight) wx_yield = true;
}

static void report_attempt_failure(Attempt kind, const char *why) {
  attempt = Attempt::None;
  if (kind == Attempt::Restore) {
    Serial.printf("[net] restore failed: %s\n", why);
    reconnect_delay.start(millis());
  } else {
    connect_failed(why);
  }
}

static void begin_attempt(Attempt kind, const char *ssid, const char *pass) {
  if (kind == Attempt::Connect) {
    snprintf(att_ssid, sizeof(att_ssid), "%s", ssid);
    snprintf(att_pass, sizeof(att_pass), "%s", pass);
  }
  link_known = g_wifi_connected = false;
  link_loss.clear();
  last_disc_reason.store(0);
  if (!WiFi.STA.connect(ssid, pass[0] ? pass : nullptr)) {
    report_attempt_failure(kind, "Could not start connection");
    return;
  }
  attempt = kind;
  attempt_timer.start(millis());
  Serial.printf("[net] %s \"%s\"\n", kind == Attempt::Restore ? "restoring" : "connecting to", ssid);
}

static void stop_connect(void) {
  esp_err_t err = esp_wifi_disconnect();
  if (err != ESP_OK)
    Serial.printf("[net] disconnect failed: %s\n", esp_err_to_name(err));
}

/* ---------------- lifecycle ---------------- */
void net_init(void) {
  if (netprefs.begin("netcfg", true)) {
    load_credentials();
    if (netprefs.isKey("zip")) {
      String z = netprefs.getString("zip", "");
      snprintf(g_wx_zip, sizeof(g_wx_zip), "%.5s", z.c_str());
    }
    if (g_wx_zip[0] && netprefs.isKey("tz")) {
      String z = netprefs.getString("tz", "");
      snprintf(g_clock_tz, sizeof(g_clock_tz), "%s", z.c_str());
      clock_tz_known = g_clock_tz[0] != 0;
      if (netprefs.isKey("tzoff")) {
        clock_tz_offset = netprefs.getLong("tzoff", 0);
        clock_has_tz_offset = true;
      }
    }
    netprefs.end();
  }
  WiFi.persistent(false);   /* credentials are ours (netcfg) */
  if (!WiFi.mode(WIFI_STA)) {
    Serial.printf("[net] failed to start STA\n");
    snprintf(g_wifi_err, sizeof(g_wifi_err), "Wi-Fi unavailable");
    g_wifi_state = WIFI_UI_FAILED;
    return;
  }
  esp_err_t storage_err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (storage_err != ESP_OK) {
    Serial.printf("[net] failed to set RAM-only Wi-Fi storage: %s\n", esp_err_to_name(storage_err));
    snprintf(g_wifi_err, sizeof(g_wifi_err), "Wi-Fi unavailable");
    g_wifi_state = WIFI_UI_FAILED;
    return;
  }
  radio_ready = true;
  WiFi.setAutoReconnect(false);   /* net_loop owns regular reconnects */
  WiFi.onEvent(on_wifi_event);
  esp_err_t event_err = esp_event_handler_instance_register(
      WIFI_EVENT, WIFI_EVENT_SCAN_DONE, on_idf_scan_done, nullptr, &scan_event_instance);
  if (event_err == ESP_OK) {
    scan_event_registered = true;
  } else {
    Serial.printf("[net] scan event registration failed: %s\n", esp_err_to_name(event_err));
  }
  if (have_stored) {
    Serial.printf("[net] auto-connect to stored \"%s\"\n", stored_ssid);
    net_request_connect(stored_ssid, stored_pass);
  } else {
    Serial.printf("[net] no stored network; idle\n");
  }
  if (g_wx_zip[0]) Serial.printf("[net] ZIP %s\n", g_wx_zip);
  clock_apply_tz();
}

static void clear_scan_results(void) {
  esp_err_t err = esp_wifi_clear_ap_list();
  if (err != ESP_OK)
    Serial.printf("[net] clear scan results failed: %s\n", esp_err_to_name(err));
}

/* Read and release the driver list, or return -1 on failure. */
static int scan_collect(uint32_t status) {
  if (status != 0) {
    clear_scan_results();
    Serial.printf("[net] scan failed in driver (status %lu)\n",
                  (unsigned long)status);
    return -1;
  }
  uint16_t found = 0;
  esp_err_t err = esp_wifi_scan_get_ap_num(&found);
  uint16_t returned = 0;
  if (err == ESP_OK) {
    returned = found < WIFI_SCAN_MAX ? found : WIFI_SCAN_MAX;
    /* get_ap_records frees the driver list; with 0 to fetch,
     * clear it explicitly */
    if (returned == 0) err = esp_wifi_clear_ap_list();
    else err = esp_wifi_scan_get_ap_records(&returned, scan_records);
  }
  if (err != ESP_OK) {
    clear_scan_results();
    Serial.printf("[net] scan result retrieval failed: %s\n", esp_err_to_name(err));
    return -1;
  }
  for (uint16_t i = 0; i < returned; i++) {
    const wifi_ap_record_t &ap = scan_records[i];
    panel_wifi::copy_ssid(g_wifi_scan_list[i].ssid, sizeof(g_wifi_scan_list[i].ssid), ap.ssid,
                          sizeof(ap.ssid));
    g_wifi_scan_list[i].rssi = ap.rssi;
    g_wifi_scan_list[i].secured = ap.authmode != WIFI_AUTH_OPEN;
  }
  Serial.printf("[net] scan done: %u networks (found %u), loop stack min free %u\n",
                (unsigned)returned, (unsigned)found,
                (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  return returned;
}

static void scan_finish(int count) {
  scan_launched = false;
  scan_stopping = false;
  g_scan_failed = count < 0;
  if (count >= 0) {
    g_scan_count = count;
    g_scan_gen++;
  }
  if (g_wifi_state == WIFI_UI_SCANNING)
    g_wifi_state = g_wifi_connected ? WIFI_UI_CONNECTED_LIST : WIFI_UI_LIST;
}

void net_loop(void) {
  uint32_t now = millis();
  if (!radio_ready) {
    if (connect_requested || scan_requested) {
      if (scan_requested) g_scan_failed = true;
      connect_requested = scan_requested = false;
      snprintf(g_wifi_err, sizeof(g_wifi_err), "Wi-Fi unavailable");
      g_wifi_state = WIFI_UI_FAILED;
    }
    return;
  }

  /* --- collect a finished weather cycle FIRST: several
   * blocks below return early, and a queued radio job waits
   * on wx_inflight clearing, which happens only here --- */
  if (wx_inflight) {
    bool done = false, ok = false, yielded = false;
    WeatherData data;
    char zip[6];
    char tz[48] = "";
    long tzoff = 0;
    bool has_tzoff = false;
    portENTER_CRITICAL(&wx_mux);
    if (wx_done) {
      done = true;
      wx_done = false;
      ok = wx_done_ok;
      yielded = wx_done_yielded;
      if (ok) {
        data = wx_done_data;
        memcpy(tz, wx_done_tz, sizeof(tz));
        tzoff = wx_done_tzoff;
        has_tzoff = wx_done_has_tzoff;
      }
      memcpy(zip, wx_done_zip, sizeof(zip));
    }
    portEXIT_CRITICAL(&wx_mux);
    if (done) {
      wx_inflight = false;
      zip[sizeof(zip) - 1] = 0;
      /* a result for a ZIP the user has since changed is
       * dropped (net_set_zip already re-armed wx_due) */
      if (ok && strcmp(zip, g_wx_zip) == 0) {
        g_wx = data;
        tz[sizeof(tz) - 1] = 0;
        clock_store_tz(tz, tzoff, has_tzoff);
      }
      /* a yielded cycle did not fail: retry right after the
       * radio job instead of in 30 min */
      if (yielded) wx_due = true;
    }
  }

  const bool connected = WiFi.status() == WL_CONNECTED;
  if (link_known) {
    if (connected) {
      read_link_facts(now, !g_wifi_connected);
      g_wifi_connected = true;
      link_loss.clear();
    } else {
      g_wifi_connected = false;
      if (!link_loss.active) link_loss.start(now);
    }
  }

  /* --- clock: SNTP runs only connected-idle (see clock_tick).
   * Placed before the early returns below so a queued scan or
   * connect stops it in this same pass. --- */
  clock_tick(connected && g_wifi_connected,
             scan_launched || scan_requested || connect_requested ||
             attempt != Attempt::None || restore_delay.active ||
             reconnect_delay.active || wx_inflight);

  /* --- a running scan: completion / timeout. Handled whatever
   * the UI state is (a connect may have been queued behind it,
   * moving the state to CONNECTING); the result list is
   * published either way, the state lands only if still
   * SCANNING. --- */
  if (scan_launched) {
    const uint32_t status = scan_event_status.exchange(SCAN_EVENT_PENDING);
    if (status != SCAN_EVENT_PENDING) {
      if (scan_stopping) {
        clear_scan_results();
        scan_finish(-1);
      } else {
        scan_finish(scan_collect(status));
      }
    } else if (!scan_stopping) {
      if (now - scan_started_at < 60000) return;
      esp_err_t stop_err = esp_wifi_scan_stop();
      if (stop_err != ESP_OK)
        Serial.printf("[net] scan stop after timeout failed: %s\n", esp_err_to_name(stop_err));
      Serial.printf("[net] scan timed out\n");
      scan_stopping = true;
      scan_started_at = now;
    } else if (now - scan_started_at >= 2000) {
      /* No later scan may mistake this scan's callback for its own. */
      Serial.printf("[net] missing scan stop event; scans disabled until reboot\n");
      scan_event_registered = false;
      scan_finish(-1);
    }
    return;   /* one radio job per pass is enough */
  }
  if (!scan_event_registered &&
      scan_event_status.exchange(SCAN_EVENT_PENDING) != SCAN_EVENT_PENDING)
    clear_scan_results();

  if (attempt != Attempt::None) {
    if (connected) {
      if (attempt == Attempt::Restore) restore_succeeded();
      else connect_succeeded();
    } else if (attempt_timer.elapsed(now, 15000)) {
      const char *why = failure_text();
      stop_connect();
      report_attempt_failure(attempt, why);
    }
    return;
  }

  if (link_known && link_loss.elapsed(now, 5000) && !connect_requested) {
    Serial.printf("[net] link lost; reconnecting\n");
    net_request_connect(stored_ssid, stored_pass);
  }

  const bool restore_requested = !scan_requested &&
      (restore_delay.elapsed(now, 3000) || reconnect_delay.elapsed(now, 30000));
  if ((connect_requested || restore_requested) && !wx_inflight) {
    /* STA.connect() otherwise waits up to 1 s for a disconnect.
     * Wait for the old association/IP to go away across loop passes. */
    if (connected || WiFi.STA.connected()) {
      if (!disconnect_wait.active) {
        stop_connect();
        disconnect_wait.start(millis());
      } else if (disconnect_wait.elapsed(now, 1000)) {
        connect_requested = false;
        restore_delay.clear();
        if (restore_requested) reconnect_delay.start(now);
        else reconnect_delay.clear();
        disconnect_wait.clear();
        snprintf(g_wifi_err, sizeof(g_wifi_err), "Could not disconnect");
        g_wifi_state = WIFI_UI_FAILED;
        Serial.printf("[net] network change aborted: disconnect timed out\n");
      }
      return;
    }
    disconnect_wait.clear();
    restore_delay.clear();
    reconnect_delay.clear();
    if (connect_requested) {
      connect_requested = false;
      g_wifi_state = scan_requested ? WIFI_UI_SCANNING : WIFI_UI_CONNECTING;
      begin_attempt(Attempt::Connect, pend_ssid, pend_pass);
    } else {
      begin_attempt(Attempt::Restore, stored_ssid, stored_pass);
    }
    return;  /* Attempt timer was started after this pass's time snapshot. */
  }

  if (scan_requested && !wx_inflight) {
    scan_requested = false;
    g_wifi_state = WIFI_UI_SCANNING;
    if (!scan_event_registered) {
      Serial.printf("[net] scan not started: no ESP-IDF scan event handler\n");
      scan_finish(-1);
      return;
    }
    wifi_scan_config_t config = {};
    config.show_hidden = false;
    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    config.scan_time.active.min = 100;
    config.scan_time.active.max = 300;
    scan_event_status.store(SCAN_EVENT_PENDING);
    esp_err_t err = esp_wifi_scan_start(&config, false);
    if (err == ESP_OK) {
      scan_launched = true;
      scan_started_at = now;
      Serial.printf("[net] scan started\n");
    } else {
      Serial.printf("[net] scan failed to start: %s\n", esp_err_to_name(err));
      scan_finish(-1);
    }
    return;
  }

  /* --- weather cadence (the fetch itself runs in its own
   * task — see the weather section header; finished cycles
   * are collected at the top of this function, this side
   * only issues new ones). RADIO DISCIPLINE (owner rule,
   * 2026-12-09): a cycle is issued ONLY from the
   * connected-idle state — link up, no scan / connect /
   * restore in flight, no radio job queued, no cycle already
   * out. Disconnected panels do not issue fetches. --- */
  if (g_wifi_connected && !restore_delay.active &&
      !connect_requested && !scan_requested && !wx_inflight &&
      g_wx_zip[0] && (!wx_backoff.active || wx_backoff.elapsed(now, 60000)) &&
      (wx_due || now - wx_last_attempt >= 30UL * 60UL * 1000UL)) {
    wx_backoff.clear();
    wx_due = false;
    wx_yield = false;
    wx_last_attempt = now;
    if (!wx_task) {
      /* created lazily on the first cycle, so the stack is
       * only spent once weather is actually in use */
      if (xTaskCreatePinnedToCore(wx_task_fn, "wxfetch", 16384, nullptr,
                                  1, &wx_task, 0) != pdPASS) {
        wx_task = nullptr;
        wx_due = true;
        wx_backoff.start(now);
        Serial.printf("[net] weather task creation failed; retry in 60 s\n");
        return;
      }
    }
    portENTER_CRITICAL(&wx_mux);
    memcpy(wx_req_zip, g_wx_zip, sizeof(wx_req_zip));
    portEXIT_CRITICAL(&wx_mux);
    wx_inflight = true;
    xTaskNotifyGive(wx_task);
  }
}
