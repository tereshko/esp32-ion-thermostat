/* Panel FULL UI — ESP32-S3 + ST7796U + FT6336U
 * Arduino + LovyanGFX (real display/touch drivers) + LVGL 9. No ESPHome.
 * Full port of firmware/panel-ui-s3.yaml (22 screens).
 *
 * No Wi-Fi / HA / OTA (owner's rule): flashing by USB, all state is
 * local (NVS). Sensors are real: SHT40 (0x44) and TSL2591 (0x29)
 * on the aux I2C bus (SDA GPIO15, SCL GPIO16). Without a clock
 * source, time-dependent behavior stays inert — same as the ESPHome
 * build behaved while its SNTP clock was invalid.
 *
 * Display glue: LGFX pin config comes from panel-fw-test (correct
 * colors and touch map on the real panel). The flush swaps the
 * RGB565 bytes IN PLACE with lv_draw_sw_rgb565_swap, then pushes
 * the buffer with the SYNCHRONOUS tft.pushImage() between
 * startWrite()/endWrite() and signals flush_ready(). DMA flush
 * (pushImageDMA) is PROHIBITED in this project: decoded from a
 * hardware backtrace 2026-12-04 — LovyanGFX _alloc_dmadesc
 * returns NULL unchecked on this memory configuration and the
 * first flush panics (StoreProhibited at NULL+4). Synchronous
 * pushImage only. The LovyanGFX "canon" flush (lgfx::swap565_t
 * at transfer time + endWrite() before flush_ready) is likewise
 * banned: that build came up with a permanently black screen on
 * the real panel. Do not "fix" this flush back to any vendor
 * pattern without a bench in front of you. SPI runs at 40 MHz
 * (kept from the cleanup pass): the bench is wired with loose
 * Dupont jumpers, and 80 MHz over them is the best-fitting
 * explanation for the end-of-transfer garbage blocks the owner
 * photographed on the right side of the panel.
 */

#include <Arduino.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <Wire.h>
#include <Preferences.h>
#include <LovyanGFX.hpp>
#include <lvgl.h>
#include <math.h>
#include "ui.h"

/* ================= LovyanGFX device (from panel-fw-test) ================= */
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7796 _panel_instance;
  lgfx::Bus_SPI      _bus_instance;
  lgfx::Light_PWM    _light_instance;
  lgfx::Touch_FT5x06 _touch_instance;   /* FT5x06 driver also covers FT6336 */

public:
  LGFX(void) {
    { /* SPI bus: SCK 18, MOSI 21, DC 10 */
      auto cfg = _bus_instance.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;   /* 40 MHz: bench Dupont wiring (see header) */
      cfg.freq_read  = 16000000;
      cfg.spi_3wire  = false;
      cfg.use_lock   = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = 18;
      cfg.pin_mosi = 21;
      cfg.pin_miso = -1;
      cfg.pin_dc   = 10;
      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }
    { /* Panel ST7796: CS 5, RST 12, native 320x480, colors inverted on this module */
      auto cfg = _panel_instance.config();
      cfg.pin_cs   = 5;
      cfg.pin_rst  = 12;
      cfg.pin_busy = -1;
      cfg.panel_width  = 320;
      cfg.panel_height = 480;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable = false;
      cfg.invert   = true;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = false;
      _panel_instance.config(cfg);
    }
    { /* Backlight: GPIO11 PWM */
      auto cfg = _light_instance.config();
      cfg.pin_bl = 11;
      cfg.invert = false;
      cfg.freq   = 44100;
      cfg.pwm_channel = 7;
      _light_instance.config(cfg);
      _panel_instance.setLight(&_light_instance);
    }
    { /* Touch FT6336U: I2C SDA 8, SCL 9 @400kHz, INT 13, RST 14, addr 0x38 */
      auto cfg = _touch_instance.config();
      cfg.x_min = 0;
      cfg.x_max = 319;
      cfg.y_min = 0;
      cfg.y_max = 479;
      cfg.pin_int = 13;
      cfg.pin_rst = 14;
      cfg.bus_shared = false;
      cfg.offset_rotation = 0;
      cfg.i2c_port = 0;
      cfg.i2c_addr = 0x38;
      cfg.pin_sda = 8;
      cfg.pin_scl = 9;
      cfg.freq = 400000;
      _touch_instance.config(cfg);
      _panel_instance.setTouch(&_touch_instance);
    }
    setPanel(&_panel_instance);
  }
};

static LGFX tft;
static lv_display_t *g_disp = nullptr;

/* ================= perf instrumentation =================
 * [perf] timing split: "transfer" = time inside tft.pushImage in
 * disp_flush; "render" = the rest of the lv_timer_handler call
 * (handler time minus the transfer that happened inside it). One
 * summary line every 5 s in loop(). PERF_LOG 0 strips it all. */
#if PERF_LOG
static uint32_t g_perf_xfer_total_us = 0;  /* monotonic: loop() deltas it per handler call */
static uint32_t g_perf_win_xfer_sum = 0, g_perf_win_xfer_max = 0, g_perf_win_bands = 0;
static uint32_t g_perf_win_hdl_sum = 0, g_perf_win_hdl_max = 0, g_perf_win_hdl_calls = 0;
static uint32_t g_perf_win_rnd_sum = 0, g_perf_win_rnd_max = 0;
static uint32_t g_perf_win_frames = 0;
#endif

/* ================= LVGL glue (bench-proven flush, see header) ================= */
static const uint32_t SCR_W = 320;
static const uint32_t SCR_H = 480;
static const uint32_t BUF_LINES = 40;

static void disp_flush(lv_display_t *display, const lv_area_t *area, uint8_t *data) {
  uint32_t w = lv_area_get_width(area);
  uint32_t h = lv_area_get_height(area);
  lv_draw_sw_rgb565_swap(data, w * h);            /* panel wants swapped RGB565 */
  tft.startWrite();
#if PERF_LOG
  uint32_t xfer_t0 = micros();
#endif
  tft.pushImage(area->x1, area->y1, w, h, (uint16_t *)data);   /* synchronous push, NO DMA (see header) */
#if PERF_LOG
  uint32_t xfer_us = micros() - xfer_t0;
  g_perf_xfer_total_us += xfer_us;
  g_perf_win_xfer_sum += xfer_us;
  if (xfer_us > g_perf_win_xfer_max) g_perf_win_xfer_max = xfer_us;
  g_perf_win_bands++;
  if (lv_display_flush_is_last(display)) {
    g_perf_win_frames++;
    perf_screen_done();                            /* completes a pending screen-change mark */
  }
#endif
  lv_display_flush_ready(display);
  tft.endWrite();                                  /* close the transaction after ready */
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data) {
  uint16_t x = 0, y = 0;
  if (tft.getTouch(&x, &y)) {
    data->state = LV_INDEV_STATE_PRESSED;
    data->point.x = x;
    data->point.y = y;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
}

/* ================= sensors ================= */
float g_temp_c = NAN;
float g_hum = NAN;
float g_lux = NAN;
bool g_tsl_ok = false;
uint32_t g_uptime_s = 0;

static uint8_t crc8_sht(const uint8_t *d, int len) {
  uint8_t crc = 0xFF;
  for (int i = 0; i < len; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
  }
  return crc;
}

/* --- aux I2C bus (Wire1: SDA GPIO15, SCL GPIO16) --- */
static void wire1_begin(void) {
  Wire1.begin(15, 16, 400000);
}

/* --- TSL2591 (0x29): silent if absent, retried every sensor cycle --- */
static bool tsl_write(uint8_t reg, uint8_t val) {
  Wire1.beginTransmission(0x29);
  Wire1.write(0xA0 | reg);
  Wire1.write(val);
  uint8_t rc = Wire1.endTransmission();
  return rc == 0;
}
static bool tsl_read(uint8_t reg, uint8_t *buf, int n) {
  Wire1.beginTransmission(0x29);
  Wire1.write(0xA0 | reg);
  uint8_t rc = Wire1.endTransmission(false);
  if (rc != 0) return false;
  if (Wire1.requestFrom(0x29, n) != n) return false;
  for (int i = 0; i < n; i++) buf[i] = Wire1.read();
  return true;
}
static void tsl_probe(void) {
  uint8_t id = 0;
  if (tsl_read(0x12, &id, 1) && id == 0x50) {
    /* g_tsl_ok only after BOTH config writes ACK: a sensor that
     * answers its ID but refuses configuration must not be marked
     * ready (review F-09) — tsl_cycle() retries the probe while
     * g_tsl_ok stays false. */
    bool ok_en  = tsl_write(0x00, 0x03);  /* ENABLE: PON | AEN */
    /* CONTROL: AGAIN (bits 5:4) = 25x, ATIME (bits 2:0) = 200 ms.
     * 0x11, not 0x12: 0x12 encodes ATIME 300 ms, which contradicts
     * both the integration this firmware assumes and the CPL
     * constant in tsl_cycle() (12.2549 = 200 ms * 25x / 408). */
    bool ok_ctl = tsl_write(0x01, 0x11);
    if (ok_en && ok_ctl) {
      g_tsl_ok = true;
      Serial.printf("[panel-fw] TSL2591 found\n");
    } else {
      g_tsl_ok = false;
      g_lux = NAN;
      Serial.printf("[panel-fw] TSL2591 config write failed (enable=%d control=%d) — will retry\n",
                    (int)ok_en, (int)ok_ctl);
    }
  } else {
    g_tsl_ok = false;
    g_lux = NAN;
  }
}
static void tsl_cycle(void) {
  if (!g_tsl_ok) { tsl_probe(); return; }
  uint8_t b[4];
  if (!tsl_read(0x14, b, 4)) { g_tsl_ok = false; g_lux = NAN; return; }
  uint32_t ch0 = b[0] | ((uint32_t)b[1] << 8);
  uint32_t ch1 = b[2] | ((uint32_t)b[3] << 8);
  if (ch0 == 0) { g_lux = 0; return; }
  float ratio = (float)ch1 / (float)ch0;
  float lux = ((float)ch0 - (float)ch1) * (1.0f - ratio) / 12.2549f; /* CPL @200ms/25x */
  g_lux = lux < 0 ? 0 : lux;
}

/* --- SHT40 (0x44): measure cycle every 2 s, non-blocking ---
 * Failure visibility (2026-12-04, owner photo showed "--" for
 * temperature and humidity with no way to tell why): the read
 * status is a small state machine, and every CHANGE is logged —
 * the first result after boot included. One log line therefore
 * says whether the sensor is absent on the bus (no ACK on the
 * measure command), answers garbage (read/CRC fail), or is fine.
 * The heartbeat carries the same status word. */
enum ShtStat { SHT_UNKNOWN = 0, SHT_OK, SHT_NO_ACK, SHT_BAD_READ };
static ShtStat g_sht_stat = SHT_UNKNOWN;
static const char *sht_stat_str(ShtStat s) {
  switch (s) {
    case SHT_OK: return "OK";
    case SHT_NO_ACK: return "NO-ACK (absent on aux bus?)";
    case SHT_BAD_READ: return "BAD-READ (I2C/CRC fail)";
    default: return "UNKNOWN";
  }
}
static void sht_set_stat(ShtStat s) {
  if (s == g_sht_stat) return;
  g_sht_stat = s;
  if (s == SHT_OK)
    Serial.printf("[panel-fw] SHT40: %s — %.1f C, %.0f %%RH\n",
                  sht_stat_str(s), (double)g_temp_c, (double)g_hum);
  else
    Serial.printf("[panel-fw] SHT40: %s — main screen shows '--'\n", sht_stat_str(s));
}
static void sht_cycle(uint32_t now) {
  static uint32_t next_due = 0;
  static bool measuring = false;
  static uint32_t meas_t = 0;
  if (!measuring) {
    if ((int32_t)(now - next_due) < 0) return;
    Wire1.beginTransmission(0x44);
    Wire1.write(0xFD); /* high-precision measurement */
    uint8_t rc = Wire1.endTransmission();
    if (rc == 0) {
      measuring = true;
      meas_t = now;
    } else {
      g_temp_c = NAN; g_hum = NAN;
      sht_set_stat(SHT_NO_ACK);
      next_due = now + 2000;
      tsl_cycle();
    }
    return;
  }
  if (now - meas_t < 12) return;
  measuring = false;
  uint8_t b[6];
  bool ok = Wire1.requestFrom(0x44, 6) == 6;
  next_due = now + 2000;
  if (ok) {
    for (int i = 0; i < 6; i++) b[i] = Wire1.read();
    ok = crc8_sht(b, 2) == b[2] && crc8_sht(b + 3, 2) == b[5];
  }
  if (ok) {
    uint32_t rt = ((uint32_t)b[0] << 8) | b[1];
    uint32_t rh = ((uint32_t)b[3] << 8) | b[4];
    g_temp_c = -45.0f + 175.0f * ((float)rt / 65535.0f) + S.sht40_cal_offset;
    float h = -6.0f + 125.0f * ((float)rh / 65535.0f);
    g_hum = h < 0 ? 0 : (h > 100 ? 100 : h);
    sht_set_stat(SHT_OK);
  } else {
    g_temp_c = NAN; g_hum = NAN;
    sht_set_stat(SHT_BAD_READ);
  }
  tsl_cycle();
}

/* ================= state persistence (NVS) ================= */
static Preferences prefs;

/* Lock-screen PIN (F-14): stored under its own Preferences key,
 * outside the PersistPack layout, so the pack format is untouched.
 * Factory default 1234 until changed in Settings. Loaded by
 * load_state(); written by pin_code_save(). */
char g_pin_code[5] = "1234";
void pin_code_save(const char *code) {
  snprintf(g_pin_code, sizeof(g_pin_code), "%s", code);
  if (prefs.begin("panel", false)) {
    prefs.putString("pincode", g_pin_code);
    prefs.end();
    Serial.printf("[pin] code updated and stored\n");
  } else {
    Serial.printf("[pin] WARNING: NVS open failed — new code kept in RAM only\n");
  }
}
struct PersistPack {
  int32_t i[32];
  float f[3];
};
static void pack_persist(PersistPack &p) {
  int k = 0;
  p.i[k++] = S.ui_mode; p.i[k++] = S.fan_mode; p.i[k++] = S.circ_min;
  p.i[k++] = S.heat_sp; p.i[k++] = S.cool_sp;
  p.i[k++] = S.home_h; p.i[k++] = S.home_c; p.i[k++] = S.away_h; p.i[k++] = S.away_c;
  p.i[k++] = S.sleep_h; p.i[k++] = S.sleep_c;
  p.i[k++] = S.day_h; p.i[k++] = S.day_c; p.i[k++] = S.eve_h; p.i[k++] = S.eve_c;
  p.i[k++] = S.night_h; p.i[k++] = S.night_c;
  p.i[k++] = S.profiles_on;
  p.i[k++] = S.vac_on; p.i[k++] = S.vac_days; p.i[k++] = S.vac_h; p.i[k++] = S.vac_c;
  p.i[k++] = S.ref_source;
  p.i[k++] = S.bright_auto; p.i[k++] = S.night_mode; p.i[k++] = S.snd_touch;
  p.i[k++] = S.pin_enabled; p.i[k++] = S.vol_pct;
  p.i[k++] = S.wd_noheat; p.i[k++] = S.wd_long; p.i[k++] = S.alert_low; p.i[k++] = S.alert_hum;
  p.f[0] = S.bright_man; p.f[1] = S.filter_hours; p.f[2] = S.sht40_cal_offset;
}
/* Enum-like values are used as array indices in ui.cpp (mode_en[4],
 * pill_w[4], spd[4], fn3[4], prof_names[7], pn[3]) with no range
 * checks there. A corrupt or stale NVS entry would read out of
 * bounds, so every such value is validated right after loading:
 * out of range -> safe default + a [cp] log line. The corrected
 * values are written back by the next save_state_if_changed(). */
static void nvs_clamp(const char *field, int &v, int lo, int hi, int safe) {
  if (v < lo || v > hi) {
    Serial.printf("[cp] NVS clamp: %s=%d -> %d\n", field, v, safe);
    v = safe;
  }
}
static void load_state(void) {
  prefs.begin("panel", true);
  S.ui_mode = prefs.getInt("mode", S.ui_mode);
  S.fan_mode = prefs.getInt("fan", S.fan_mode);
  S.circ_min = prefs.getInt("circ", S.circ_min);
  S.heat_sp = prefs.getInt("hsp", S.heat_sp);
  S.cool_sp = prefs.getInt("csp", S.cool_sp);
  S.home_h = prefs.getInt("hh", S.home_h);   S.home_c = prefs.getInt("hc", S.home_c);
  S.away_h = prefs.getInt("ah", S.away_h);   S.away_c = prefs.getInt("ac", S.away_c);
  S.sleep_h = prefs.getInt("sh", S.sleep_h); S.sleep_c = prefs.getInt("sc", S.sleep_c);
  S.day_h = prefs.getInt("dh", S.day_h);     S.day_c = prefs.getInt("dc", S.day_c);
  S.eve_h = prefs.getInt("eh", S.eve_h);     S.eve_c = prefs.getInt("ec", S.eve_c);
  S.night_h = prefs.getInt("nh", S.night_h); S.night_c = prefs.getInt("nc", S.night_c);
  S.profiles_on = prefs.getInt("prof", S.profiles_on);
  S.vac_on = prefs.getInt("vac", S.vac_on);
  S.vac_days = prefs.getInt("vd", S.vac_days);
  S.vac_h = prefs.getInt("vh", S.vac_h);
  S.vac_c = prefs.getInt("vc", S.vac_c);
  S.ref_source = prefs.getInt("ref", S.ref_source);
  S.bright_man = prefs.getFloat("bman", S.bright_man);
  S.bright_auto = prefs.getInt("bauto", S.bright_auto);
  S.night_mode = prefs.getInt("night", S.night_mode);
  S.snd_touch = prefs.getInt("snd", S.snd_touch);
  S.pin_enabled = prefs.getInt("pin", S.pin_enabled);
  /* PIN (F-14): own key, not part of PersistPack. A stored code
   * must be exactly 4 digits; anything else (missing/corrupt)
   * falls back to the factory default. */
  if (prefs.getString("pincode", g_pin_code, sizeof(g_pin_code)) == 0)
    strcpy(g_pin_code, "1234");
  {
    bool ok = strlen(g_pin_code) == 4;
    for (int i = 0; ok && i < 4; i++)
      ok = g_pin_code[i] >= '0' && g_pin_code[i] <= '9';
    if (!ok) {
      strcpy(g_pin_code, "1234");
      Serial.printf("[cp] stored PIN invalid -> default 1234\n");
    }
  }
  S.vol_pct = prefs.getInt("vol", S.vol_pct);
  S.filter_hours = prefs.getFloat("filt", S.filter_hours);
  S.wd_noheat = prefs.getInt("wdnh", S.wd_noheat);
  S.wd_long = prefs.getInt("wdlg", S.wd_long);
  S.alert_low = prefs.getInt("alow", S.alert_low);
  S.alert_hum = prefs.getInt("ahum", S.alert_hum);
  S.sht40_cal_offset = prefs.getFloat("cal", S.sht40_cal_offset);
  prefs.end();
  /* Validate enum-like values used as array indices (see nvs_clamp).
   * active_profile / prof_edit are runtime-only (not persisted),
   * but they index prof_names[7] / pn[3], so they are checked at
   * the same point. circ_min is not an index but a fixed option
   * set (the Fan circulation picker values). */
  nvs_clamp("ui_mode", S.ui_mode, 0, 3, 0);              /* -> Off */
  nvs_clamp("fan_mode", S.fan_mode, 0, 3, 0);            /* -> Auto */
  nvs_clamp("active_profile", S.active_profile, 0, 6, 0);/* -> Home */
  nvs_clamp("prof_edit", S.prof_edit, 0, 2, 0);          /* -> Day */
  nvs_clamp("ref_source", S.ref_source, 0, 3, 3);        /* -> Average (factory default) */
  {
    static const int circ_opts[7] = {0, 5, 10, 15, 20, 25, 30};
    bool circ_ok = false;
    for (int i = 0; i < 7; i++) if (S.circ_min == circ_opts[i]) circ_ok = true;
    if (!circ_ok) {
      Serial.printf("[cp] NVS clamp: circ_min=%d -> 0\n", S.circ_min);
      S.circ_min = 0;
    }
  }
}
/* Full numeric validation (review F-04): nvs_clamp above covers
 * only the enum/index fields. The plain numeric fields and floats
 * were loaded unchecked, so a corrupt or stale NVS entry could put
 * a NaN setpoint or an out-of-range threshold into the UI and the
 * control math. Ranges are the UI's own limits (stepper guards in
 * step_cb, slider ranges in the brightness/volume builders), not
 * new policy: setpoint heat 50..85, cool ..99 with the project's
 * deadband rule (cool >= heat + 3, fixed by raising cool, exactly
 * as the steppers do); vac_days 1..30; vol 0..100 %; brightness
 * slider 15..100 %; wd_noheat 5..60; wd_long 15..120;
 * alert_low 40..65; alert_hum 40..80. Floats must be finite;
 * filter_hours is a plain counter (finite, not negative);
 * sht40_cal_offset has no UI control; it must be finite and is
 * clamped to +/-10.0 C — a larger offset is a corrupt entry, not
 * a calibration. Every fix is logged; corrected values are written back
 * by the next save_state_if_changed(). */
static void nvs_range(const char *field, int &v, int lo, int hi) {
  int nv = v < lo ? lo : (v > hi ? hi : v);
  if (nv != v) {
    Serial.printf("[cp] NVS validate: %s=%d -> %d\n", field, v, nv);
    v = nv;
  }
}
static void nvs_pair(const char *hf, int &h, const char *cf, int &c) {
  nvs_range(hf, h, 50, 85);
  nvs_range(cf, c, 50, 99);
  if (c < h + 3) {
    Serial.printf("[cp] NVS validate: %s=%d -> %d (deadband over %s=%d)\n",
                  cf, c, h + 3, hf, h);
    c = h + 3;
  }
}
static void validate_state(void) {
  nvs_pair("heat_sp", S.heat_sp, "cool_sp", S.cool_sp);
  nvs_pair("home_h", S.home_h, "home_c", S.home_c);
  nvs_pair("away_h", S.away_h, "away_c", S.away_c);
  nvs_pair("sleep_h", S.sleep_h, "sleep_c", S.sleep_c);
  nvs_pair("day_h", S.day_h, "day_c", S.day_c);
  nvs_pair("eve_h", S.eve_h, "eve_c", S.eve_c);
  nvs_pair("night_h", S.night_h, "night_c", S.night_c);
  nvs_pair("vac_h", S.vac_h, "vac_c", S.vac_c);
  nvs_range("vac_days", S.vac_days, 1, 30);
  nvs_range("vol_pct", S.vol_pct, 0, 100);
  nvs_range("wd_noheat", S.wd_noheat, 5, 60);
  nvs_range("wd_long", S.wd_long, 15, 120);
  nvs_range("alert_low", S.alert_low, 40, 65);
  nvs_range("alert_hum", S.alert_hum, 40, 80);
  if (!isfinite(S.bright_man)) {
    Serial.printf("[cp] NVS validate: bright_man not finite -> 0.85\n");
    S.bright_man = 0.85f;
  } else if (S.bright_man < 0.15f || S.bright_man > 1.0f) {
    float nv = S.bright_man < 0.15f ? 0.15f : 1.0f;
    Serial.printf("[cp] NVS validate: bright_man=%.3f -> %.3f\n",
                  (double)S.bright_man, (double)nv);
    S.bright_man = nv;
  }
  if (!isfinite(S.filter_hours) || S.filter_hours < 0.0f) {
    Serial.printf("[cp] NVS validate: filter_hours=%.3f -> 0\n", (double)S.filter_hours);
    S.filter_hours = 0.0f;
  }
  if (!isfinite(S.sht40_cal_offset)) {
    Serial.printf("[cp] NVS validate: sht40_cal_offset not finite -> 0\n");
    S.sht40_cal_offset = 0.0f;
  } else if (S.sht40_cal_offset < -10.0f || S.sht40_cal_offset > 10.0f) {
    float nv = S.sht40_cal_offset < -10.0f ? -10.0f : 10.0f;
    Serial.printf("[cp] NVS validate: sht40_cal_offset=%.3f -> %.3f\n",
                  (double)S.sht40_cal_offset, (double)nv);
    S.sht40_cal_offset = nv;
  }
}
static void save_state_if_changed(void) {
  static PersistPack last;
  static bool have_last = false;
  PersistPack cur;
  pack_persist(cur);
  if (have_last && memcmp(&cur, &last, sizeof(cur)) == 0) return;
  /* last/have_last are updated only after a fully written save
   * (F-15): if the NVS open fails, the state stays dirty and the
   * next 1 s call retries instead of believing the save happened. */
  if (!prefs.begin("panel", false)) {
    Serial.printf("[cp] NVS save: prefs.begin failed — will retry\n");
    return;
  }
  prefs.putInt("mode", S.ui_mode); prefs.putInt("fan", S.fan_mode); prefs.putInt("circ", S.circ_min);
  prefs.putInt("hsp", S.heat_sp); prefs.putInt("csp", S.cool_sp);
  prefs.putInt("hh", S.home_h); prefs.putInt("hc", S.home_c);
  prefs.putInt("ah", S.away_h); prefs.putInt("ac", S.away_c);
  prefs.putInt("sh", S.sleep_h); prefs.putInt("sc", S.sleep_c);
  prefs.putInt("dh", S.day_h); prefs.putInt("dc", S.day_c);
  prefs.putInt("eh", S.eve_h); prefs.putInt("ec", S.eve_c);
  prefs.putInt("nh", S.night_h); prefs.putInt("nc", S.night_c);
  prefs.putInt("prof", S.profiles_on);
  prefs.putInt("vac", S.vac_on); prefs.putInt("vd", S.vac_days);
  prefs.putInt("vh", S.vac_h); prefs.putInt("vc", S.vac_c);
  prefs.putInt("ref", S.ref_source);
  prefs.putFloat("bman", S.bright_man); prefs.putInt("bauto", S.bright_auto);
  prefs.putInt("night", S.night_mode); prefs.putInt("snd", S.snd_touch);
  prefs.putInt("pin", S.pin_enabled); prefs.putInt("vol", S.vol_pct);
  prefs.putFloat("filt", S.filter_hours);
  prefs.putInt("wdnh", S.wd_noheat); prefs.putInt("wdlg", S.wd_long);
  prefs.putInt("alow", S.alert_low); prefs.putInt("ahum", S.alert_hum);
  prefs.putFloat("cal", S.sht40_cal_offset);
  prefs.end();
  last = cur;
  have_last = true;
}

/* ================= backlight engine (YAML 2 s interval) ================= */
static void backlight_tick(void) {
  float target;
  bool manual = false;
  if (lv_screen_active() == g_scr[SCR_STANDBY]) {
    /* night dimming needs a clock (22:00-07:00); without one the
     * standby level is the plain 0.30, as in the YAML when its
     * clock was invalid. */
    target = 0.30f;
  } else if (S.bright_auto && g_tsl_ok && !isnan(g_lux)) {
    float lx = g_lux;
    target = (lx < 2) ? 0.30f : (lx < 10) ? 0.45f : (lx < 60) ? 0.65f : (lx < 250) ? 0.85f : 1.0f;
  } else {
    target = S.bright_man;
    manual = true;
  }
  /* Manual mode applies on ANY change of the rounded PWM step:
   * the old 0.03 deadband swallowed small slider moves whole
   * (the saved level and the lit level diverged, review F-07).
   * The deadband stays for the automatic/standby targets, where
   * it damps lux jitter around the band edges. */
  uint8_t tgt_byte = (uint8_t)(target * 255.0f + 0.5f);
  uint8_t cur_byte = (uint8_t)(S.bright_cur * 255.0f + 0.5f);
  bool apply = manual ? (tgt_byte != cur_byte)
                      : (fabsf(target - S.bright_cur) > 0.03f);
  if (apply) {
    S.bright_cur = target;
    tft.setBrightness(tgt_byte);
  }
}

/* ================= bench counters (YAML 60 s interval) =================
 * The time-profile boundary switching from the same YAML interval
 * needs a valid clock and stays inert in this build (kTimeValid).
 *
 * Counter semantics (F-03):
 *  - Demand is split by side. Heat mode demands heat only, Cool mode
 *    cool only; Auto demands whichever side of the setpoint pair the
 *    room temperature is on; Off demands neither.
 *  - stat_heat_min accrues heat demand minutes only, stat_cool_min
 *    cool demand minutes only.
 *  - filter_hours accrues any equipment call (heat or cool): the
 *    filter sees total HVAC runtime.
 *  - stat_cycles counts equipment starts (see the F-08 policy below).
 *
 * Sensor-outage policy (F-08): the call state is three-valued.
 * prev_call is -1 (unknown), 0 (known off) or 1 (known on). A cycle
 * counts only on a KNOWN off -> on transition of the combined call.
 * While the SHT40 reading is NAN the state is unknown: the outage
 * accrues no minutes and counts no cycles, and the first valid
 * reading afterwards only re-establishes the baseline — a front out
 * of unknown is not a cycle. Boot also starts unknown. */
static void counters_tick(void) {
  if (isnan(g_temp_c)) { S.prev_call = -1; return; }
  float rtf = g_temp_c * 9.0f / 5.0f + 32.0f;
  int eh = eff_heat();
  int ec = eff_cool();
  int m = S.ui_mode;
  bool heat_call = (m == 1 || m == 3) && rtf < eh - 0.3f;
  bool cool_call = (m == 2 || m == 3) && rtf > ec + 0.3f;
  bool hvac_call = heat_call || cool_call;
  if (heat_call) S.stat_heat_min += 1;
  if (cool_call) S.stat_cool_min += 1;
  if (hvac_call) {
    S.filter_hours += 1.0f / 60.0f;
    if (S.prev_call == 0) S.stat_cycles += 1;
  }
  if (hvac_call || S.fan_mode != 0) S.stat_fan_min += 1;
  S.prev_call = hvac_call ? 1 : 0;
}

/* ================= Arduino ================= */
/* LVGL tick source (LVGL 9 runtime callback): LVGL reads millis()
 * itself; loop() no longer advances the tick with lv_tick_inc(). */
static uint32_t tick_millis_cb(void) { return (uint32_t)millis(); }

static const char *reset_reason_str(void) {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "reset pin";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "int watchdog";
    case ESP_RST_TASK_WDT:  return "task watchdog";
    case ESP_RST_WDT:       return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT:  return "brownout";
    default:                return "unknown";
  }
}

void setup(void) {
  Serial.begin(115200);
  delay(200);
  /* Boot checkpoints: the reset reason prints first (panic vs
   * watchdog vs brownout), then a [cp] line after every init
   * stage (plus one per screen inside build_all_screens), so a
   * crash or hang localizes from a single monitor log. */
  Serial.printf("[panel-fw] boot — full UI build 1.2 (LovyanGFX + LVGL9, no ESPHome), build %s %s\n",
                __DATE__, __TIME__);
  Serial.printf("[panel-fw][cp] reset reason: %d (%s) (1=poweron 3=sw 4=panic 5=int-wdt 6=task-wdt 7=wdt 9=brownout)\n",
                (int)esp_reset_reason(), reset_reason_str());
  Serial.printf("[panel-fw] chip %s rev %d, flash %u MB, psram %u MB\n",
                ESP.getChipModel(), ESP.getChipRevision(),
                (unsigned)(ESP.getFlashChipSize() / (1024 * 1024)),
                (unsigned)(ESP.getPsramSize() / (1024 * 1024)));

  load_state();
  validate_state();
  Serial.printf("[panel-fw][cp] state loaded\n");

  tft.init();
  Serial.printf("[panel-fw][cp] display init done\n");
  tft.setRotation(0);                    /* portrait 320x480, connector on top.
                                          * If the panel comes up rotated 180 deg,
                                          * this becomes setRotation(2) — one digit. */
  tft.setBrightness(217);                /* 85% until the engine takes over */
  Serial.printf("[panel-fw] panel %ldx%ld rotation %d\n",
                (long)tft.width(), (long)tft.height(), tft.getRotation());

  wire1_begin();                         /* aux bus: SHT40 + TSL2591 */
  tsl_probe();
  Serial.printf("%s\n", g_tsl_ok ? "[panel-fw][cp] aux bus ready"
                                  : "[panel-fw][cp] aux bus ready (TSL2591 absent)");

  lv_init();
  lv_tick_set_cb(tick_millis_cb);
  Serial.printf("[panel-fw][cp] lv_init done\n");

  g_disp = lv_display_create(tft.width(), tft.height());
  lv_display_set_flush_cb(g_disp, disp_flush);
  /* Partial draw buffers in internal (DMA-capable) RAM */
  static uint8_t *buf1 = (uint8_t *)heap_caps_malloc(SCR_W * BUF_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  static uint8_t *buf2 = (uint8_t *)heap_caps_malloc(SCR_W * BUF_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  /* Draw buffers MUST land in internal DMA-capable SRAM (never
   * PSRAM): the SPI DMA reads them while the panel clocks data
   * out, and PSRAM bandwidth/latency over the Dupont bench wiring
   * is the other half of the right-edge garbage story. Prove the
   * placement in the boot log; a failed allocation is fatal here,
   * not a silent NULL handed to LVGL. */
  Serial.printf("[panel-fw][cp] draw buffers: buf1 %p internal=%d, buf2 %p internal=%d (%u bytes each)\n",
                (void *)buf1, buf1 ? (int)esp_ptr_internal(buf1) : -1,
                (void *)buf2, buf2 ? (int)esp_ptr_internal(buf2) : -1,
                (unsigned)(SCR_W * BUF_LINES * 2));
  if (!buf1 || !buf2) {
    Serial.printf("[panel-fw][FATAL] draw buffer allocation failed — halting\n");
    while (true) delay(1000);
  }
  lv_display_set_buffers(g_disp, buf1, buf2, SCR_W * BUF_LINES * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);

  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_read);
  lv_indev_set_scroll_limit(indev, 14);  /* YAML v7 touch scroll threshold */

  Serial.printf("[panel-fw][cp] display+buffers+indev ready, building screens\n");
  if (!build_all_screens()) {
    /* A missing screen would crash or strand the UI later; stop
     * here with the failing screen already named by the builder,
     * same halt pattern as the draw-buffer FATAL above. */
    Serial.printf("[panel-fw][FATAL] screen build incomplete — halting\n");
    while (true) delay(1000);
  }
  Serial.printf("[panel-fw][cp] all screens built\n");
  lv_screen_load(g_scr[SCR_MAIN]);
  Serial.printf("[panel-fw][cp] main screen loaded\n");
  refresh_ui(true);
  Serial.printf("[panel-fw][cp] first refresh done\n");
  backlight_tick();
  Serial.printf("[panel-fw] UI ready, free heap %u\n", (unsigned)ESP.getFreeHeap());
}

void loop(void) {
  static uint32_t t_refresh = 0, t_backlight = 0, t_heap = 0, t_counters = 0;
#if PERF_LOG
  static uint32_t t_perf = 0;
#endif
  uint32_t now = millis();
  g_uptime_s = now / 1000;

#if PERF_LOG
  uint32_t xfer_before = g_perf_xfer_total_us;
  uint32_t hdl_t0 = micros();
#endif
  uint32_t wait_ms = lv_timer_handler();
#if PERF_LOG
  perf_screen_print_pending();  /* recorded by disp_flush during the handler; printed here, outside the SPI transaction */
  uint32_t hdl_us = micros() - hdl_t0;
  uint32_t in_hdl_xfer_us = g_perf_xfer_total_us - xfer_before;
  uint32_t rnd_us = hdl_us > in_hdl_xfer_us ? hdl_us - in_hdl_xfer_us : 0;
  g_perf_win_hdl_sum += hdl_us;
  if (hdl_us > g_perf_win_hdl_max) g_perf_win_hdl_max = hdl_us;
  g_perf_win_hdl_calls++;
  g_perf_win_rnd_sum += rnd_us;
  if (rnd_us > g_perf_win_rnd_max) g_perf_win_rnd_max = rnd_us;
  if (now - t_perf >= 5000) {
    t_perf = now;
    Serial.printf("[perf] 5s: xfer avg %u us max %u us (%u bands), handler avg %u us max %u us (%u calls), render avg %u us max %u us, frames %u\n",
                  g_perf_win_bands ? (unsigned)(g_perf_win_xfer_sum / g_perf_win_bands) : 0,
                  (unsigned)g_perf_win_xfer_max, (unsigned)g_perf_win_bands,
                  g_perf_win_hdl_calls ? (unsigned)(g_perf_win_hdl_sum / g_perf_win_hdl_calls) : 0,
                  (unsigned)g_perf_win_hdl_max, (unsigned)g_perf_win_hdl_calls,
                  g_perf_win_hdl_calls ? (unsigned)(g_perf_win_rnd_sum / g_perf_win_hdl_calls) : 0,
                  (unsigned)g_perf_win_rnd_max, (unsigned)g_perf_win_frames);
    g_perf_win_xfer_sum = g_perf_win_xfer_max = g_perf_win_bands = 0;
    g_perf_win_hdl_sum = g_perf_win_hdl_max = g_perf_win_hdl_calls = 0;
    g_perf_win_rnd_sum = g_perf_win_rnd_max = 0;
    g_perf_win_frames = 0;
  }
#endif

  sht_cycle(now);

  if (now - t_refresh >= 1000) {
    t_refresh = now;
    refresh_ui(false);
    save_state_if_changed();
  }
  if (now - t_backlight >= 2000) {
    t_backlight = now;
    backlight_tick();
  }
  if (now - t_counters >= 60000) {
    t_counters = now;
    counters_tick();
  }
  if (now - t_heap >= 5000) {
    t_heap = now;
    int act_idx = -1;
    lv_obj_t *act_scr = lv_screen_active();
    for (int i = 0; i < SCR_COUNT; i++) if (g_scr[i] == act_scr) { act_idx = i; break; }
    Serial.printf("[panel-fw][hb] heap %u, psram free %u, up %u s, screen %d, sht40 %s\n",
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram(),
                  (unsigned)g_uptime_s, act_idx, sht_stat_str(g_sht_stat));
  }

  /* idle 60 s -> standby (YAML lvgl on_idle) */
  if (g_disp && lv_display_get_inactive_time(g_disp) > 60000
      && lv_screen_active() != g_scr[SCR_STANDBY]) {
    go(SCR_STANDBY);
  }

  /* Arm any screen change queued during this pass (or by the
   * housekeeping above) only now, with lv_timer_handler() done:
   * the async callback can then fire no earlier than the next
   * handler pass, after the pressed-state frame has been flushed. */
  nav_pump();

  /* Sleep until LVGL's next timer is due (the handler's return
   * value) instead of the old fixed delay(5). Capped at 20 ms:
   * the housekeeping above (sensors, refresh, backlight) is
   * millis-polled and tolerates that granularity, and the cap
   * keeps the loop responsive if LVGL ever reports a far-out
   * next timer. A return of 0 means a timer is already due —
   * still yield 1 ms so the loop never busy-spins. */
  if (wait_ms == 0) wait_ms = 1;
  else if (wait_ms > 20) wait_ms = 20;
  delay(wait_ms);
}
