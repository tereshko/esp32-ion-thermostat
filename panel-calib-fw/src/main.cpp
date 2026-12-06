/* Panel CALIB — ESP32-S3 + ST7796U + FT6336U
 * Arduino + LovyanGFX + LVGL 9. No ESPHome, no Wi-Fi / HA / OTA.
 *
 * Purpose: let the owner pick the ST7796 picture settings BY EYE
 * on the real panel. One test screen (grayscale ramp, neutral
 * gray patches, RGBCMY strip, the UI's own text samples and a
 * replica of the panel-fw mode-picker card) plus four buttons:
 *
 *   < Prev / Next >  cycle five register variants:
 *       V1  B + INV ON    (LovyanGFX init block — the control,
 *                          exactly what panel-fw runs today)
 *       V2  A + INV ON    (vendor QDtech block for this module)
 *       V3  A + INV OFF
 *       V4  B + INV OFF
 *       V5  C + INV ON    (block B, but E0/E1 from a live-shield
 *                          dump — the weak-source gamma)
 *   INV              toggles inversion live (raw 0x21 / 0x20)
 *   GAMSET           cycles the panel's preset gamma curves
 *                    (command 0x26: 0x01 -> 0x04 -> 0x02 -> 0x08)
 *
 * Variant blocks are applied at RUNTIME with raw
 * writeCommand/writeData inside startWrite/endWrite: block
 * registers as direct commands, E0/E1 inside the CSCON wrapper
 * (F0 C3, F0 96 -> E0 -> E1 -> F0 3C, F0 69), then the inversion
 * as a RAW 0x21/0x20 command — never tft.invertDisplay(), which
 * XORs against cfg.invert. The selection (variant + inversion +
 * gamset) is stored in NVS and re-applied at boot right after
 * tft.init().
 *
 * Block sources (read from the files, 2026-12-04):
 *   A = panel/vendor-ft6336/ST7796_Init.h (vendor TFT_eSPI-style
 *       init for this QDtech module).
 *   B = LovyanGFX Panel_ST7796.hpp getInitCommands() list0 in
 *       panel-fw/.pio/libdeps — byte-for-byte what tft.init()
 *       writes today. That list contains NO B7, NO B0 and NO C0
 *       writes, so block B below writes none of them either:
 *       "as now" means those registers stay untouched.
 *   C = E0/E1 only, both identical (live-shield dump, weak
 *       source); every other register comes from block B.
 *   For block A, B6 is not touched (the vendor file has no B6;
 *   the B6 value from LovyanGFX init stays in the panel).
 *
 * Display glue is panel-fw's, unchanged: in-place RGB565 swap +
 * SYNCHRONOUS tft.pushImage() flush. DMA flush (pushImageDMA)
 * is PROHIBITED: decoded from a hardware backtrace 2026-12-04 —
 * LovyanGFX _alloc_dmadesc returns NULL unchecked on this
 * memory configuration and the first flush panics
 * (StoreProhibited at NULL+4). SPI 40 MHz (Dupont bench wiring).
 */

#include <Arduino.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <Preferences.h>
#include <LovyanGFX.hpp>
#include <lvgl.h>
#include "fonts.h"

/* ================= LovyanGFX device (identical to panel-fw) ================= */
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
      cfg.freq_write = 40000000;   /* 40 MHz: bench Dupont wiring */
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

/* ================= LVGL glue (panel-fw's flush, unchanged) ================= */
static const uint32_t SCR_W = 320;
static const uint32_t SCR_H = 480;
static const uint32_t BUF_LINES = 40;

static void disp_flush(lv_display_t *display, const lv_area_t *area, uint8_t *data) {
  uint32_t w = lv_area_get_width(area);
  uint32_t h = lv_area_get_height(area);
  lv_draw_sw_rgb565_swap(data, w * h);            /* panel wants swapped RGB565 */
  tft.startWrite();
  tft.pushImage(area->x1, area->y1, w, h, (uint16_t *)data);   /* synchronous push, NO DMA */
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

/* ================= ST7796 register blocks =================
 * A: vendor QDtech init (panel/vendor-ft6336/ST7796_Init.h).
 * B: LovyanGFX Panel_ST7796.hpp list0 (what tft.init() writes).
 * C: E0/E1 only (live-shield dump), rest = block B. */
static const uint8_t A_B4[] = {0x02};
static const uint8_t A_B7[] = {0xC6};
static const uint8_t A_C0[] = {0xC0, 0x00};
static const uint8_t A_C1[] = {0x13};
static const uint8_t A_C2[] = {0xA7};
static const uint8_t A_C5[] = {0x21};
static const uint8_t A_E8[] = {0x40, 0x8A, 0x1B, 0x1B, 0x23, 0x0A, 0xAC, 0x33};
static const uint8_t A_E0[] = {0xD2, 0x05, 0x08, 0x06, 0x05, 0x02, 0x2A, 0x44,
                               0x46, 0x39, 0x15, 0x15, 0x2D, 0x32};
static const uint8_t A_E1[] = {0x96, 0x08, 0x0C, 0x09, 0x09, 0x25, 0x2E, 0x43,
                               0x42, 0x35, 0x11, 0x11, 0x28, 0x2E};

static const uint8_t B_B4[] = {0x01};
static const uint8_t B_B6[] = {0x80, 0x22, 0x3B};
static const uint8_t B_C1[] = {0x06};
static const uint8_t B_C2[] = {0xA7};
static const uint8_t B_C5[] = {0x18};
static const uint8_t B_E8[] = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33};
static const uint8_t B_E0[] = {0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54,
                               0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B};
static const uint8_t B_E1[] = {0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43,
                               0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B};

static const uint8_t C_E0[] = {0xF0, 0x03, 0x05, 0x09, 0x0C, 0x0F, 0x3E, 0x77,
                               0x4F, 0x0F, 0x17, 0x17, 0x21, 0x23};
static const uint8_t C_E1[] = {0xF0, 0x03, 0x05, 0x09, 0x0C, 0x0F, 0x3E, 0x77,
                               0x4F, 0x0F, 0x17, 0x17, 0x21, 0x23};

/* ================= variants & state ================= */
struct Variant {
  char block;          /* 'A', 'B' or 'C' (C = B registers + C gamma) */
  bool inv_default;
  const char *name;    /* canonical label from the task */
};
static const Variant VARIANTS[5] = {
  {'B', true,  "B + INV ON"},
  {'A', true,  "A + INV ON"},
  {'A', false, "A + INV OFF"},
  {'B', false, "B + INV OFF"},
  {'C', true,  "C + INV ON"},
};
/* GAMSET cycle order prescribed by the task: 01 -> 04 -> 02 -> 08 */
static const uint8_t GAMSET_VALS[4] = {0x01, 0x04, 0x02, 0x08};

static int  g_variant = 0;      /* 0..4 */
static bool g_inv_on  = true;   /* effective inversion (INV can override) */
static int  g_gam     = 0;      /* index into GAMSET_VALS */

static Preferences prefs;

static void save_state(void) {
  prefs.begin("calib", false);
  prefs.putInt("var", g_variant);
  prefs.putInt("inv", g_inv_on ? 1 : 0);
  prefs.putInt("gam", g_gam);
  prefs.end();
}

static void load_state(void) {
  prefs.begin("calib", true);
  g_variant = prefs.getInt("var", 0);
  int inv = prefs.getInt("inv", -1);
  g_gam = prefs.getInt("gam", 0);
  prefs.end();
  if (g_variant < 0 || g_variant > 4) g_variant = 0;
  if (g_gam < 0 || g_gam > 3) g_gam = 0;
  g_inv_on = (inv < 0) ? VARIANTS[g_variant].inv_default : (inv != 0);
}

/* ================= runtime register application ================= */
static void wr(uint8_t cmd, const uint8_t *d, uint8_t n) {
  tft.writeCommand(cmd);
  for (uint8_t i = 0; i < n; i++) tft.writeData(d[i]);
}

/* E0/E1 only inside the CSCON wrapper, per the task. */
static void apply_gamma(const uint8_t *e0, const uint8_t *e1) {
  tft.writeCommand(0xF0); tft.writeData(0xC3);
  tft.writeCommand(0xF0); tft.writeData(0x96);
  wr(0xE0, e0, 14);
  wr(0xE1, e1, 14);
  tft.writeCommand(0xF0); tft.writeData(0x3C);
  tft.writeCommand(0xF0); tft.writeData(0x69);
}

/* Caller wraps in startWrite/endWrite. Block registers are direct
 * commands; gamma goes through apply_gamma; inversion is the
 * caller's job (raw 0x21/0x20 after the block). */
static void apply_block(char blk) {
  if (blk == 'A') {
    /* B6 deliberately untouched for block A (not in vendor file) */
    wr(0xB4, A_B4, sizeof(A_B4));
    wr(0xB7, A_B7, sizeof(A_B7));
    wr(0xC0, A_C0, sizeof(A_C0));
    wr(0xC1, A_C1, sizeof(A_C1));
    wr(0xC2, A_C2, sizeof(A_C2));
    wr(0xC5, A_C5, sizeof(A_C5));
    wr(0xE8, A_E8, sizeof(A_E8));
    apply_gamma(A_E0, A_E1);
  } else {
    /* Block B writes no B7 / B0 / C0 — the LovyanGFX init list
     * has none, so "as now" leaves them untouched. */
    wr(0xB4, B_B4, sizeof(B_B4));
    wr(0xB6, B_B6, sizeof(B_B6));
    wr(0xC1, B_C1, sizeof(B_C1));
    wr(0xC2, B_C2, sizeof(B_C2));
    wr(0xC5, B_C5, sizeof(B_C5));
    wr(0xE8, B_E8, sizeof(B_E8));
    if (blk == 'C') apply_gamma(C_E0, C_E1);
    else            apply_gamma(B_E0, B_E1);
  }
}

static void apply_inversion(void) {
  tft.startWrite();
  tft.writeCommand(g_inv_on ? 0x21 : 0x20);   /* raw, NOT invertDisplay() */
  tft.endWrite();
}

static void apply_gamset(void) {
  tft.startWrite();
  tft.writeCommand(0x26);
  tft.writeData(GAMSET_VALS[g_gam]);
  tft.endWrite();
}

/* Full state: block first, then inversion, then gamset. */
static void apply_all(void) {
  tft.startWrite();
  apply_block(VARIANTS[g_variant].block);
  tft.writeCommand(g_inv_on ? 0x21 : 0x20);
  tft.writeCommand(0x26);
  tft.writeData(GAMSET_VALS[g_gam]);
  tft.endWrite();
  Serial.printf("[calib] applied V%d (%s), effective INV %s, GAMSET 0x26=0x%02X\n",
                g_variant + 1, VARIANTS[g_variant].name,
                g_inv_on ? "ON" : "OFF", GAMSET_VALS[g_gam]);
}

/* ================= test screen ================= */
static lv_obj_t *lbl_variant = nullptr;
static lv_obj_t *lbl_gamset  = nullptr;
static lv_obj_t *lbl_inv_btn = nullptr;

static int gamset_curve(uint8_t v) {  /* ST7796 GAMSET: 01/02/04/08 = curve 1/2/3/4 */
  switch (v) {
    case 0x01: return 1;
    case 0x02: return 2;
    case 0x04: return 3;
    case 0x08: return 4;
    default:   return 0;
  }
}

static void update_labels(void) {
  char buf[48];
  /* Header shows the EFFECTIVE combination: variant block letter
   * + live inversion state, so an INV override never lies. */
  snprintf(buf, sizeof(buf), "V%d: %c + INV %s",
           g_variant + 1, VARIANTS[g_variant].block, g_inv_on ? "ON" : "OFF");
  lv_label_set_text(lbl_variant, buf);
  snprintf(buf, sizeof(buf), "GAMSET 0x26 = 0x%02X (curve %d)",
           GAMSET_VALS[g_gam], gamset_curve(GAMSET_VALS[g_gam]));
  lv_label_set_text(lbl_gamset, buf);
  lv_label_set_text(lbl_inv_btn, g_inv_on ? "INV ON" : "INV OFF");
}

static void prev_cb(lv_event_t *e) {
  (void)e;
  g_variant = (g_variant + 4) % 5;
  g_inv_on = VARIANTS[g_variant].inv_default;
  apply_all();
  save_state();
  update_labels();
}
static void next_cb(lv_event_t *e) {
  (void)e;
  g_variant = (g_variant + 1) % 5;
  g_inv_on = VARIANTS[g_variant].inv_default;
  apply_all();
  save_state();
  update_labels();
}
static void inv_cb(lv_event_t *e) {
  (void)e;
  g_inv_on = !g_inv_on;
  apply_inversion();
  save_state();
  update_labels();
  Serial.printf("[calib] INV toggled -> %s\n", g_inv_on ? "ON (0x21)" : "OFF (0x20)");
}
static void gamset_cb(lv_event_t *e) {
  (void)e;
  g_gam = (g_gam + 1) % 4;
  apply_gamset();
  save_state();
  update_labels();
  Serial.printf("[calib] GAMSET -> 0x26 = 0x%02X (curve %d)\n",
                GAMSET_VALS[g_gam], gamset_curve(GAMSET_VALS[g_gam]));
}

static lv_obj_t *mk_label(lv_obj_t *p, int x, int y, int w, const lv_font_t *f,
                          uint32_t col, const char *txt) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, txt);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return l;
}

static lv_obj_t *mk_box(lv_obj_t *p, int x, int y, int w, int h, uint32_t col) {
  lv_obj_t *b = lv_obj_create(p);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(b, 0, 0);
  lv_obj_set_style_radius(b, 0, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_set_scrollable(b, false);
  lv_obj_set_clickable(b, false);
  return b;
}

static lv_obj_t *mk_btn(lv_obj_t *p, int x, int y, int w, int h,
                        const char *txt, lv_event_cb_t cb, lv_obj_t **lbl_out) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x1F1F1F), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(b, lv_color_hex(0x333333), 0);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, &font_m20, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
  lv_obj_center(l);
  if (lbl_out) *lbl_out = l;
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  return b;
}

static void build_screen(void) {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_set_scrollable(scr, false);

  /* header: effective variant (font 24 bold) + GAMSET line */
  lbl_variant = mk_label(scr, 0, 4, 320, &font_b24, 0xFFFFFF, "");
  lbl_gamset  = mk_label(scr, 0, 29, 320, &font_m20, 0xB5B5B5, "");

  /* grayscale ramp: 16 steps 0..255, full width */
  for (int i = 0; i < 16; i++) {
    uint32_t v = (uint32_t)(i * 17);
    mk_box(scr, i * 20, 52, 20, 22, (v << 16) | (v << 8) | v);
  }

  /* neutral gray patches 25% / 50% / 75% */
  static const uint32_t gv[3] = {64, 128, 191};
  static const char *gt[3] = {"25%", "50%", "75%"};
  for (int i = 0; i < 3; i++) {
    lv_obj_t *p = mk_box(scr, 5 + i * 105, 78, 100, 46,
                         (gv[i] << 16) | (gv[i] << 8) | gv[i]);
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, gt[i]);
    lv_obj_set_style_text_font(l, &font_m20, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(i == 2 ? 0x000000 : 0xFFFFFF), 0);
    lv_obj_center(l);
  }

  /* RGBCMY strip */
  static const uint32_t rgb[6] = {0xFF0000, 0x00FF00, 0x0000FF,
                                  0x00FFFF, 0xFF00FF, 0xFFFF00};
  static const int rgbw[6] = {54, 54, 53, 53, 53, 53};
  int rx = 0;
  for (int i = 0; i < 6; i++) {
    mk_box(scr, rx, 128, rgbw[i], 16, rgb[i]);
    rx += rgbw[i];
  }

  /* text samples — the panel UI's own fonts and sizes */
  mk_label(scr, 0, 150, 320, &font_b32, 0xFFFFFF, "Main Menu");
  mk_label(scr, 0, 184, 320, &font_b24, 0xFFFFFF, "System Mode");
  mk_label(scr, 0, 210, 320, &font_20,  0xFFFFFF, "Heat / Cool / Auto / Off");

  /* Picker card replica — panel-fw geometry and colors exactly:
   * card 244 wide, radius 20, border 1 #333333 on #1F1F1F,
   * rows 52 high with #2E2E2E bottom dividers, clip_corner on,
   * selected row SEL_LIGHT #DCE6F2 with ON_LIGHT #12233D text.
   * "Cool" is marked, mirroring the owner's hardware photo. */
  const int cw = 244, rh = 52, n = 4;
  const int ch = n * rh + 2;
  lv_obj_t *card = lv_obj_create(scr);
  lv_obj_set_size(card, cw, ch);
  lv_obj_set_pos(card, (320 - cw) / 2, 232);
  lv_obj_set_style_bg_color(card, lv_color_hex(0x1F1F1F), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_border_color(card, lv_color_hex(0x333333), 0);
  lv_obj_set_style_radius(card, 20, 0);
  lv_obj_set_style_clip_corner(card, true, 0);
  lv_obj_set_style_pad_all(card, 0, 0);
  lv_obj_set_scrollable(card, false);
  lv_obj_set_layout(card, LV_LAYOUT_FLEX);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(card, 0, 0);
  static const char *pnames[4] = {"Heat", "Cool", "Auto", "Off"};
  const int sel = 1;  /* Cool */
  for (int i = 0; i < n; i++) {
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, rh);
    lv_obj_set_flex_grow(row, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0xDCE6F2), 0);
    lv_obj_set_style_bg_opa(row, i == sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(row, 0, 0);
    lv_obj_set_style_border_width(row, (i == n - 1) ? 0 : 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(0x2E2E2E), 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, pnames[i]);
    lv_obj_set_style_text_font(l, &font_24, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(i == sel ? 0x12233D : 0xFFFFFF), 0);
  }

  /* buttons: Prev / Next / INV / GAMSET
   * (the "<" / ">" are plain ASCII: the Nunito builds have no
   * U+25C0/U+25B6 triangle glyphs) */
  mk_btn(scr, 2,   446, 70, 32, "< Prev",  prev_cb,   nullptr);
  mk_btn(scr, 76,  446, 70, 32, "Next >",  next_cb,   nullptr);
  mk_btn(scr, 150, 446, 76, 32, "INV ON",  inv_cb,    &lbl_inv_btn);
  mk_btn(scr, 230, 446, 88, 32, "GAMSET",  gamset_cb, nullptr);

  update_labels();
}

/* ================= Arduino ================= */
void setup(void) {
  Serial.begin(115200);
  delay(200);
  Serial.printf("[calib] boot — ST7796 picture calibration, build %s %s\n",
                __DATE__, __TIME__);

  load_state();
  Serial.printf("[calib] saved state: V%d (%s), INV %s, GAMSET idx %d\n",
                g_variant + 1, VARIANTS[g_variant].name,
                g_inv_on ? "ON" : "OFF", g_gam);

  tft.init();
  tft.setRotation(0);                    /* portrait 320x480, as panel-fw */
  apply_all();                           /* saved variant, right after init */
  tft.setBrightness(217);                /* 85%, same as panel-fw boot */
  Serial.printf("[calib] panel %ldx%ld, variant applied\n",
                (long)tft.width(), (long)tft.height());

  lv_init();
  g_disp = lv_display_create(tft.width(), tft.height());
  lv_display_set_flush_cb(g_disp, disp_flush);
  /* Partial draw buffers in internal (DMA-capable) RAM — panel-fw's
   * placement, proven in its boot log; a failed allocation is fatal. */
  static uint8_t *buf1 = (uint8_t *)heap_caps_malloc(SCR_W * BUF_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  static uint8_t *buf2 = (uint8_t *)heap_caps_malloc(SCR_W * BUF_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  Serial.printf("[calib][cp] draw buffers: buf1 %p internal=%d, buf2 %p internal=%d\n",
                (void *)buf1, buf1 ? (int)esp_ptr_internal(buf1) : -1,
                (void *)buf2, buf2 ? (int)esp_ptr_internal(buf2) : -1);
  if (!buf1 || !buf2) {
    Serial.printf("[calib][FATAL] draw buffer allocation failed — halting\n");
    while (true) delay(1000);
  }
  lv_display_set_buffers(g_disp, buf1, buf2, SCR_W * BUF_LINES * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);

  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_read);

  build_screen();
  Serial.printf("[calib] UI ready, free heap %u\n", (unsigned)ESP.getFreeHeap());
}

void loop(void) {
  static uint32_t last_ms = 0;
  static uint32_t t_hb = 0;
  uint32_t now = millis();
  lv_tick_inc(now - last_ms);
  last_ms = now;
  lv_timer_handler();
  if (now - t_hb >= 5000) {
    t_hb = now;
    Serial.printf("[calib][hb] heap %u, V%d, INV %s, GAMSET 0x%02X\n",
                  (unsigned)ESP.getFreeHeap(), g_variant + 1,
                  g_inv_on ? "ON" : "OFF", GAMSET_VALS[g_gam]);
  }
  delay(5);
}
