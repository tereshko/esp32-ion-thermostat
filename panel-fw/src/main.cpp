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

/* ================= LVGL glue (bench-proven flush, see header) ================= */
static const uint32_t SCR_W = 320;
static const uint32_t SCR_H = 480;
static const uint32_t BUF_LINES = 40;

static void disp_flush(lv_display_t *display, const lv_area_t *area, uint8_t *data) {
  uint32_t w = lv_area_get_width(area);
  uint32_t h = lv_area_get_height(area);
  lv_draw_sw_rgb565_swap(data, w * h);            /* panel wants swapped RGB565 */
  tft.startWrite();
  tft.pushImage(area->x1, area->y1, w, h, (uint16_t *)data);   /* synchronous push, NO DMA (see header) */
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
    tsl_write(0x00, 0x03);  /* ENABLE: PON | AEN */
    tsl_write(0x01, 0x12);  /* CONTROL: gain 25x, integration 200 ms */
    g_tsl_ok = true;
    Serial.printf("[panel-fw] TSL2591 found\n");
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
static void save_state_if_changed(void) {
  static PersistPack last;
  static bool have_last = false;
  PersistPack cur;
  pack_persist(cur);
  if (have_last && memcmp(&cur, &last, sizeof(cur)) == 0) return;
  last = cur;
  have_last = true;
  prefs.begin("panel", false);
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
}

/* ================= backlight engine (YAML 2 s interval) ================= */
static void backlight_tick(void) {
  float target;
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
  }
  if (fabsf(target - S.bright_cur) > 0.03f) {
    S.bright_cur = target;
    tft.setBrightness((uint8_t)(target * 255.0f));
  }
}

/* ================= bench counters (YAML 60 s interval) =================
 * The time-profile boundary switching from the same YAML interval
 * needs a valid clock and stays inert in this build (kTimeValid). */
static void counters_tick(void) {
  if (isnan(g_temp_c)) return;
  float rtf = g_temp_c * 9.0f / 5.0f + 32.0f;
  int eh = eff_heat();
  int ec = eff_cool();
  int m = S.ui_mode;
  bool call = (m == 1 && rtf < eh - 0.3f) || (m == 2 && rtf > ec + 0.3f)
           || (m == 3 && (rtf < eh - 0.3f || rtf > ec + 0.3f));
  if (call) {
    S.filter_hours += 1.0f / 60.0f;
    S.stat_heat_min += 1;
    if (!S.prev_call) S.stat_cycles += 1;
  }
  if (call || S.fan_mode != 0) S.stat_fan_min += 1;
  S.prev_call = call ? 1 : 0;
}

/* ================= Arduino ================= */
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
  build_all_screens();
  Serial.printf("[panel-fw][cp] all screens built\n");
  lv_screen_load(g_scr[SCR_MAIN]);
  Serial.printf("[panel-fw][cp] main screen loaded\n");
  refresh_ui(true);
  Serial.printf("[panel-fw][cp] first refresh done\n");
  backlight_tick();
  Serial.printf("[panel-fw] UI ready, free heap %u\n", (unsigned)ESP.getFreeHeap());
}

void loop(void) {
  static uint32_t last_ms = 0;
  static uint32_t t_refresh = 0, t_backlight = 0, t_heap = 0, t_counters = 0;
  uint32_t now = millis();
  g_uptime_s = now / 1000;

  lv_tick_inc(now - last_ms);
  last_ms = now;
  lv_timer_handler();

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

  delay(5);
}
