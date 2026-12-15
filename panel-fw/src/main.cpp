/* Panel FULL UI — ESP32-S3 + ST7796U + FT6336U
 * Arduino + LVGL 9. Display output: esp_lcd SPI DMA by default,
 * LovyanGFX synchronous flush as compile-time fallback (below).
 * No ESPHome.
 * Full port of firmware/panel-ui-s3.yaml (22 screens).
 *
 * Panel firmware can be flashed by USB or from the Wi-Fi update screen.
 * Wi-Fi exists since 2026-12-09 for exactly two jobs, both in
 * src/net.cpp: provisioning from the panel screen (credentials
 * only in NVS) and the Open-Meteo weather fetch. Sensors are
 * real: SHT40 (0x44) and TSL2591 (0x29)
 * on the aux I2C bus (SDA GPIO15, SCL GPIO16). Without a clock
 * source, time-dependent behavior stays inert — same as the ESPHome
 * build behaved while its SNTP clock was invalid.
 *
 * Display glue: the default output path is esp_lcd (ESP-IDF) SPI
 * with a DMA queue — panel-dma-fw backend C, ported here after
 * the owner's live bench run 2026-12-07 (full redraw 128 ms ->
 * 60 ms against the old sync path). The clock shipped at a real
 * 80 MHz, then diagnostically at 40 MHz (PR #14); the owner's
 * 2026-12-11 photo showed a garbled band at 40 MHz too. The
 * flush path was audited end to end for that build: no
 * buffer-reuse race exists in either flush mode (LVGL waits
 * before every subsequent flush; tx_param is synchronous
 * polling and drains the queue; exactly one completion
 * callback per band) — the corruption is electrical, on the
 * Dupont bench wiring into a controller specified near
 * 15 MHz. Build 28 therefore ships 26.7 MHz, the SERIALIZED
 * flush, and a 30 s self-healing full redraw while idle, so a
 * corrupted band cannot persist; [hb] carries the counters
 * that prove or refute this on the bench. See
 * docs/PANEL-HARDWARE-AND-DESIGN.md. Build 1a (bisect,
 * 2026-12-07): ladder step 1 (full GPIO drive strength, CS
 * pre-transaction delay) is REVERTED after Build 1 booted
 * healthy but showed a uniformly dark panel — the physical
 * layer here is now identical to panel-dma-fw backend C, which
 * displayed correctly at 80 MHz on this same bench wiring. The
 * finished panel sits on one PCB with short traces, where
 * 80 MHz is the design point.
 * Panel init is the manual ST7796 sequence from panel-dma-fw.
 * Its gamma/power/VCOM block is selected by PANEL_INIT_VENDOR
 * below: 1 (default since the 2026-12-08 readability pass) =
 * the QDtech vendor block for this module, 0 = the original
 * LovyanGFX Panel_ST7796 list0 tuning (gamma set B). INVON,
 * COLMOD and MADCTL are shared by both. PANEL_FLUSH_ESP_LCD_DMA
 * below selects the path; = 0 restores the previous LovyanGFX
 * synchronous flush, unchanged, as a one-line fallback.
 *
 * Fix 2026-12-07 (bench: torn frames — two screens composited in
 * horizontal bands during screen changes): the DMA flush no
 * longer signals lv_display_flush_ready() from the completion
 * ISR. disp_flush() waits for its own transfer's completion on a
 * semaphore and signals ready itself, exactly once per flush —
 * the same completion contract the sync path always gave LVGL.
 * See the long comment at g_lcd_done_sem.
 *
 * Build 2 experiment (2026-12-07, PANEL_FLUSH_ASYNC below): an
 * async double-buffered flush that overlaps rendering with the
 * wire — disp_flush_async() queues the band and returns, and
 * LVGL's flush_wait_cb (disp_flush_wait) blocks on the same
 * completion semaphore when LVGL needs the busy buffer back.
 * This is NOT the banned ISR-flush_ready design: flush_ready is
 * never called by the async path at all — LVGL clears its own
 * flushing flag after the wait callback returns (lv_refr.c,
 * wait_for_flushing), and draw_buf_flush waits BEFORE every
 * flush, so at most one transfer is ever in flight and a draw
 * buffer is never rendered into while its DMA is outstanding.
 * The serialized flush remains the PANEL_FLUSH_ASYNC 0 path,
 * byte-for-byte; flip the define and rebuild if the bench
 * shows any tearing.
 *
 * The fallback flush swaps the RGB565 bytes IN PLACE with
 * lv_draw_sw_rgb565_swap, then pushes the buffer with the
 * SYNCHRONOUS tft.pushImage() between startWrite()/endWrite()
 * and signals flush_ready(). DMA flush through LovyanGFX
 * (pushImageDMA) is PROHIBITED in this project: decoded from a
 * hardware backtrace 2026-12-04 — LovyanGFX _alloc_dmadesc
 * returns NULL unchecked on this memory configuration and the
 * first flush panics (StoreProhibited at NULL+4). The LovyanGFX
 * "canon" flush (lgfx::swap565_t at transfer time + endWrite()
 * before flush_ready) is likewise banned: that build came up
 * with a permanently black screen on the real panel. Do not
 * "fix" the fallback flush back to any vendor pattern without a
 * bench in front of you.
 */

#include <Arduino.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <esp_partition.h>
#include <esp_app_desc.h>
#include <Wire.h>
#include <Preferences.h>
#include "panel_pin.h"
#include "panel_reset.h"
#include <lvgl.h>
#include <math.h>
#include "ui.h"
#include "panel_touch.h"
#include "panel_update.h"
#include "net.h"
#include "ble_sensors.h"
#include "version.h"

/* Bench 2026-12-10: screen navigation + Wi-Fi scan left only ~2.2 KB
 * of the default 8 KB loop stack unused; 16 KB keeps room for the
 * sensors still to come (watch "loop stack min free" in [hb]). */
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

/* ================= LVGL allocator: PSRAM first =================
 * LVGL is configured with LV_STDLIB_CUSTOM (include/lv_conf.h), so
 * the application supplies LVGL's core allocation functions. All
 * LVGL objects/styles/labels belong in the board's 8 MB PSRAM;
 * internal DRAM is the scarce resource needed by the Wi-Fi/TLS
 * stacks and DMA. This is deliberately not a general malloc
 * replacement: only LVGL calls these functions. The two display
 * draw buffers are allocated explicitly in setup() with
 * MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL and never pass through
 * this allocator. Internal RAM is only a fallback if a PSRAM
 * allocation/reallocation fails. */
extern "C" {

void lv_mem_init(void) {
  /* ESP-IDF heap regions are initialized before setup(). */
}

void lv_mem_deinit(void) {
  /* Nothing to release; LVGL objects live for the panel's lifetime. */
}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) {
  (void)mem;
  (void)bytes;
  return nullptr; /* Custom pools are not supported. */
}

void lv_mem_remove_pool(lv_mem_pool_t pool) {
  (void)pool;
}

void *lv_malloc_core(size_t size) {
  void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) {
    p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  return p;
}

void *lv_realloc_core(void *p, size_t new_size) {
  if (!p) return lv_malloc_core(new_size);
  if (new_size == 0) {
    heap_caps_free(p);
    return nullptr;
  }
  void *q = heap_caps_realloc(p, new_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!q) {
    q = heap_caps_realloc(p, new_size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  return q;
}

void lv_free_core(void *p) {
  heap_caps_free(p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p) {
  (void)mon_p; /* Not supported, matching LVGL's CLIB backend. */
}

lv_result_t lv_mem_test_core(void) {
  return LV_RESULT_OK;
}

} /* extern "C" */

/* ================= display output path selection =================
 * 1 (default): esp_lcd SPI DMA flush at PANEL_LCD_SPI_HZ —
 * panel-dma-fw backend C, bench-proven 2026-12-07.
 * 0: LovyanGFX synchronous pushImage flush (the previous
 * production path), byte-for-byte unchanged. If the bench ever
 * shows a black screen on the DMA path, flip this one define to
 * 0 and rebuild — no other change is needed. */
#ifndef PANEL_FLUSH_ESP_LCD_DMA
#define PANEL_FLUSH_ESP_LCD_DMA 1
#endif

/* Flush mode; only meaningful with PANEL_FLUSH_ESP_LCD_DMA 1.
 * 0 (build 28): the serialized flush — one
 * 40-line buffer, disp_flush waits for its own DMA completion
 * before returning the buffer to LVGL. Menu/standby screens
 * do not need render/wire overlap, and serialization removes
 * every pipelining variable from the artifact hunt.
 * 1 (default from build 30): asynchronous output — two 20-line buffers,
 * disp_flush_async queues each band and returns without
 * waiting, disp_flush_wait blocks on the completion semaphore
 * when LVGL reclaims the busy buffer. Audited race-free
 * 2026-12-11 (see file header); kept behind the define. */
#ifndef PANEL_FLUSH_ASYNC
#define PANEL_FLUSH_ASYNC 1
#endif

#ifndef PANEL_HARDWARE_SCROLL
#define PANEL_HARDWARE_SCROLL 0
#endif

/* Panel tuning selection for the manual ST7796 init in
 * esp_panel_init() (readability pass, 2026-12-08; research
 * report: workspace/research_notes/
 * st7796-readability-vs-ecobee-20261208-0609). 1 (default):
 * the QDtech/LCDWiki vendor block for THIS module (MSP3526,
 * ST7796 IPS) transplanted as one unit — B4 2-dot inversion,
 * B7 entry mode, C0/C1 power, C5 VCOM 1.125 V, vendor E8 and
 * E0/E1 gamma curves. 0: the previous LovyanGFX Panel_ST7796
 * list0 tuning (gamma set B, VCOM 0.90 V, 1-dot inversion).
 * Gamma, power and VCOM define one ladder and are only ever
 * swapped as a whole block; flip this one define and rebuild
 * to A/B them on the bench. */
#ifndef PANEL_INIT_VENDOR
#define PANEL_INIT_VENDOR 1
#endif

/* SPI clock of the esp_lcd path, in one place on purpose.
 * The ESP32-S3 SPI clock derives from the 80 MHz APB clock by
 * integer division, and ESP-IDF takes the direct (undivided)
 * path only for requests strictly above 60 MHz, so the
 * achievable ladder near the top is 80 / 40 / 26.7 MHz — a
 * request of exactly 60000000 silently ran at 40 MHz (the
 * earlier "60 MHz" default; verified against the ESP-IDF
 * divider code 2026-12-07). History: 80 MHz (owner decision
 * 2026-12-07) glitched on the Dupont bench wiring; 40 MHz
 * (diagnostic, PR #14) still showed a garbled band in the
 * owner's 2026-12-11 photo. Build 28 ships 26.7 MHz — the
 * next ladder step, inside the GPIO-matrix comfort zone and
 * closer to the ST7796's ~15 MHz write spec; a full frame is
 * ~92 ms of wire time. Ladder step 1 (GPIO_DRIVE_CAP_3 on
 * SCK/MOSI/CS + cs_ena_pretrans) was tried in Build 1 and
 * reverted in Build 1a — dark panel on the bench; those knobs
 * stay off. Raising the clock again waits for the final PCB
 * (short traces, native FSPI pins). */
// The current panel harness uses the native SPI2 pin map. A legacy
// harness can opt out and retains its original clock.
#ifndef PANEL_LCD_NATIVE_PINS
#define PANEL_LCD_NATIVE_PINS 1
#endif
#ifndef PANEL_LCD_SPI_HZ
#if PANEL_LCD_NATIVE_PINS
#define PANEL_LCD_SPI_HZ 40000000u
#else
#define PANEL_LCD_SPI_HZ 26666666u
#endif
#endif

#if PANEL_LCD_NATIVE_PINS
static constexpr int PIN_SCK = 12, PIN_MOSI = 11, PIN_CS = 10, PIN_DC = 5;
static constexpr int PIN_RST = 18, PIN_LED = 21;
#else
static constexpr int PIN_SCK = 18, PIN_MOSI = 21, PIN_CS = 5, PIN_DC = 10;
static constexpr int PIN_RST = 12, PIN_LED = 11;
#endif


#if PANEL_FLUSH_ESP_LCD_DMA
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "panel_scroll.h"
#include "menu_damage.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#else
#include <LovyanGFX.hpp>

/* ================= LovyanGFX device (from panel-fw-test) ================= */
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7796 _panel_instance;
  lgfx::Bus_SPI      _bus_instance;
  lgfx::Light_PWM    _light_instance;
  lgfx::Touch_FT5x06 _touch_instance;   /* FT5x06 driver also covers FT6336 */

public:
  LGFX(void) {
    { /* SPI bus */
      auto cfg = _bus_instance.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = PANEL_LCD_SPI_HZ;
      cfg.freq_read  = 16000000;
      cfg.spi_3wire  = false;
      cfg.use_lock   = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = PIN_SCK;
      cfg.pin_mosi = PIN_MOSI;
      cfg.pin_miso = -1;
      cfg.pin_dc   = PIN_DC;
      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }
    { /* Panel ST7796, native 320x480 */
      auto cfg = _panel_instance.config();
      cfg.pin_cs   = PIN_CS;
      cfg.pin_rst  = PIN_RST;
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
    { /* Backlight PWM */
      auto cfg = _light_instance.config();
      cfg.pin_bl = PIN_LED;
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
#endif
static lv_display_t *g_disp = nullptr;

/* ================= perf instrumentation =================
 * [perf] timing split: "transfer" = the display path's wire time
 * (fallback: inside tft.pushImage in disp_flush; esp_lcd: DMA
 * queue -> on_color_trans_done, accumulated in the callback);
 * "render" = the rest of the lv_timer_handler call (handler time
 * minus the in-handler transfer cost — for esp_lcd that cost is
 * the queueing plus the completion wait inside disp_flush, which
 * is also where the wire time lands). One
 * summary line every 5 s in loop(). PERF_LOG 0 strips it all. */
#if PERF_LOG
static uint32_t g_perf_xfer_total_us = 0;  /* monotonic: loop() deltas it per handler call */
/* The xfer window counters are written by the completion ISR
 * (lcd_done_cb) and drained by loop(): volatile, so the ISR
 * only ever touches volatile storage (B5 closure, 2026-12-07).
 * The remaining window counters are task-side only. */
static volatile uint32_t g_perf_win_xfer_sum = 0, g_perf_win_xfer_max = 0, g_perf_win_bands = 0;
static uint32_t g_perf_win_hdl_sum = 0, g_perf_win_hdl_max = 0, g_perf_win_hdl_calls = 0;
static uint32_t g_perf_win_rnd_sum = 0, g_perf_win_rnd_max = 0;
static uint32_t g_perf_win_frames = 0;
#endif

/* ================= LVGL glue (bench-proven flush, see header) ================= */
static const uint32_t SCR_W = 320;
static const uint32_t SCR_H = 480;
/* Draw-buffer geometry: the serialized flush uses ONE 40-line
 * buffer (its flush waits for its own completion, so LVGL can
 * never render ahead of the wire). The async flush splits the
 * same 25 600 B into TWO 20-line buffers so rendering and DMA
 * overlap; the total internal SRAM is identical either way. */
#if PANEL_FLUSH_ESP_LCD_DMA && PANEL_FLUSH_ASYNC
#ifndef PANEL_DMA_BUFFER_LINES
#define PANEL_DMA_BUFFER_LINES 20
#endif
static const uint32_t BUF_LINES = PANEL_DMA_BUFFER_LINES;
static_assert(BUF_LINES == 20 || BUF_LINES == 40);
#else
static const uint32_t BUF_LINES = 40;   /* single buffer */
#endif

/* Artifact diagnostics (build 28): cumulative counters printed
 * in [hb]. bands = color transfers submitted; winfail =
 * window-setup failures (the one designed band drop — if this
 * ever moves, the drop path is live and the log line names the
 * error); heal = idle self-healing full redraws issued. A
 * garbled band with winfail == 0 is the physical layer. */
static uint32_t g_lcd_bands = 0, g_lcd_winfail = 0, g_lcd_heals = 0;

#if PANEL_FLUSH_ESP_LCD_DMA
/* ================= esp_lcd SPI + DMA queue (panel-dma-fw backend C) ================= */
static const int PIN_T_SDA = 8, PIN_T_SCL = 9, PIN_T_INT = 13, PIN_T_RST = 14;

static esp_lcd_panel_io_handle_t g_io = nullptr;

/* Flush completion handshake (fix 2026-12-07, torn frames on the
 * bench: two screens composited in horizontal bands during screen
 * changes). The ported dma-fw glue signalled lv_display_flush_ready()
 * directly from the SPI completion ISR and trusted the chain
 * "one queued color transaction per flush -> one callback -> one
 * flush_ready" to hold under every load. That chain is an assumption,
 * not a guarantee: LVGL keeps a SINGLE `flushing` flag for both draw
 * buffers (lv_display.c: lv_display_flush_ready() just clears it), so
 * any completion that is counted early, late or twice desynchronises
 * LVGL's buffer bookkeeping from the DMA queue, and LVGL then renders
 * the next screen into a buffer whose pixels the DMA has not read
 * yet — the banded composite Anton photographed. panel-dma-fw never
 * stressed this: its screens are static (a reused buffer is rewritten
 * with identical pixels, so a desync is invisible) and its bench
 * frames were wire-bound, i.e. the callback happened to stay honest
 * under that load.
 *
 * The fix makes the invariants hold BY CONSTRUCTION, with the same
 * completion contract the proven LovyanGFX sync path gave LVGL:
 * disp_flush() does not return until THIS flush's pixel DMA has
 * actually completed (the done callback only posts a semaphore),
 * and flush_ready is then called exactly once, in order, from the
 * flush context. The ISR never touches LVGL state, and at most
 * one color transfer is ever outstanding, so a draw
 * buffer is never reused while its DMA is in flight. */
static SemaphoreHandle_t g_lcd_done_sem = nullptr;

#if PERF_LOG
static volatile uint32_t g_lcd_band_t0 = 0;
#if PANEL_FLUSH_ASYNC
static volatile bool g_lcd_band_is_last = false;
static volatile uint32_t g_async_frame_done = 0;
#endif
#endif

[[noreturn]] static void lcd_restart(const char *reason, esp_err_t err) {
  Serial.printf("[panel-fw][lcd] %s: %s; restarting\n", reason, esp_err_to_name(err));
  Serial.flush();
  esp_restart();
}

static bool IRAM_ATTR lcd_done_cb(esp_lcd_panel_io_handle_t io,
                                  esp_lcd_panel_io_event_data_t *edata,
                                  void *user_ctx) {
  (void)io; (void)edata; (void)user_ctx;
#if PERF_LOG
  uint32_t dt = micros() - g_lcd_band_t0;
  g_perf_win_xfer_sum = g_perf_win_xfer_sum + dt;
  if (dt > g_perf_win_xfer_max) g_perf_win_xfer_max = dt;
  g_perf_win_bands = g_perf_win_bands + 1;
#if PANEL_FLUSH_ASYNC
  if (g_lcd_band_is_last) g_async_frame_done = g_async_frame_done + 1;
#endif
#endif
  BaseType_t hp_task_woken = pdFALSE;
  xSemaphoreGiveFromISR(g_lcd_done_sem, &hp_task_woken);
  return hp_task_woken == pdTRUE;
}

/* --- backlight via LEDC (this path has no LovyanGFX
 * Light_PWM): same pin, channel 7 as in the LGFX config.
 * Resolution/frequency (C4, external review 2026-12-08): 10-bit
 * duty. 44,100 Hz does not divide cleanly at 10 bits from the
 * 80 MHz APB clock (divider would be 1.7715), so the timer runs
 * at divider exactly 2 -> 39,062.5 Hz actual (39,062 requested;
 * the driver stores divider 2.0), still far above flicker and
 * above the 20 kHz audibility line. The engine still speaks the
 * 0..255 byte everywhere; bl_duty_from_byte() below is the ONE
 * place a byte becomes a duty, through a gamma-2.2 curve, so
 * equal byte steps look like equal brightness steps and the low
 * end (standby 0.30, the auto bands) gains real resolution. --- */
static void bl_ledc_init(void) {
  ledc_timer_config_t timer = {};
  timer.speed_mode = LEDC_LOW_SPEED_MODE;
  timer.duty_resolution = LEDC_TIMER_10_BIT;
  timer.timer_num = LEDC_TIMER_0;
  timer.freq_hz = 39062;
  timer.clk_cfg = LEDC_AUTO_CLK;
  ledc_timer_config(&timer);
  ledc_channel_config_t ch = {};
  ch.gpio_num = PIN_LED;
  ch.speed_mode = LEDC_LOW_SPEED_MODE;
  ch.channel = LEDC_CHANNEL_7;
  /* intr_type left zeroed: deprecated in this IDF, driver-managed */
  ch.timer_sel = LEDC_TIMER_0;
  ch.duty = 0;                       /* dark until the panel is initialized */
  ch.hpoint = 0;
  ledc_channel_config(&ch);
}
static void bl_set(uint16_t duty) {
  ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_7, duty);
  ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_7);
}
/* Byte (0..255, the engine's unit) -> 10-bit LEDC duty through
 * gamma 2.2 (C4). Built once; every brightness write on the
 * esp_lcd path goes through here. */
static uint16_t bl_duty_from_byte(uint8_t b) {
  static uint16_t lut[256];
  static bool lut_ready = false;
  if (!lut_ready) {
    for (int i = 0; i < 256; i++)
      lut[i] = (uint16_t)(powf(i / 255.0f, 2.2f) * 1023.0f + 0.5f);
    lut_ready = true;
  }
  return lut[b];
}

static void lcd_cmd(uint8_t cmd, const uint8_t *data, size_t n, uint32_t delay_ms) {
  esp_err_t err = esp_lcd_panel_io_tx_param(g_io, cmd, data, n);
  if (err != ESP_OK) {
    /* An init command must never be dropped quietly: log it,
     * retry once, and log loudly if the retry also fails. The
     * sequence always continues to DISPON either way — a failed
     * command skips only itself, never the remaining commands. */
    Serial.printf("[panel-fw][lcd] init tx_param cmd 0x%02X FAILED: %s — retrying once\n",
                  cmd, esp_err_to_name(err));
    err = esp_lcd_panel_io_tx_param(g_io, cmd, data, n);
    if (err != ESP_OK) {
      Serial.printf("[panel-fw][lcd] FATAL: init cmd 0x%02X failed twice: %s — panel state unknown\n",
                    cmd, esp_err_to_name(err));
    }
  }
  if (delay_ms) delay(delay_ms);
}
#define LCD_CMD1(cmd, v, dly) do { const uint8_t _v = (v); lcd_cmd((cmd), &_v, 1, (dly)); } while (0)
#define LCD_CMDN(cmd, arr, dly) lcd_cmd((cmd), (arr), sizeof(arr), (dly))

/* Manual ST7796 init. The frame around the tuning block is
 * shared by both tunings and never changes: hardware reset
 * timings (5/20/120 ms), COLMOD 0x55 (RGB565), MADCTL 0x08
 * (rotation 0 | BGR, per Panel_LCD::update_madctl with
 * rgb_order=false) and INVON (cfg.invert=true). Inside the
 * CSCON unlock, PANEL_INIT_VENDOR selects the tuning block:
 * 1 = the QDtech/LCDWiki vendor block for the MSP3526
 * (ST7796_Init.txt for MSP3525/MSP3526, verbatim: B4 0x02
 * 2-dot inversion, B7 0xC6, C0 {C0 00}, C1 0x13, C2 0xA7,
 * C5 0x21 = VCOM 1.125 V, vendor E8, vendor E0/E1);
 * 0 = LovyanGFX Panel_ST7796 list0 (set B), byte for byte in
 * the list's own order, as backends B/C of panel-dma-fw ran
 * it on the real panel. The completion semaphore is created
 * here, before the panel IO exists, so the done callback can
 * post to it from the first color transfer on. */
static void esp_panel_init(uint32_t pclk_hz) {
  /* Display hardware reset, active low. */
  pinMode(PIN_RST, OUTPUT);
  digitalWrite(PIN_RST, HIGH); delay(5);
  digitalWrite(PIN_RST, LOW);  delay(20);
  digitalWrite(PIN_RST, HIGH); delay(120);

  spi_bus_config_t buscfg = {};
  buscfg.mosi_io_num = (gpio_num_t)PIN_MOSI;
  buscfg.miso_io_num = GPIO_NUM_NC;
  buscfg.sclk_io_num = (gpio_num_t)PIN_SCK;
  buscfg.quadwp_io_num = -1;
  buscfg.quadhd_io_num = -1;
  buscfg.max_transfer_sz = SCR_W * BUF_LINES * 2;
  ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));

  g_lcd_done_sem = xSemaphoreCreateBinary();
  if (!g_lcd_done_sem) lcd_restart("completion semaphore allocation failed", ESP_ERR_NO_MEM);

  esp_lcd_panel_io_spi_config_t io_cfg = {};
  io_cfg.dc_gpio_num = (gpio_num_t)PIN_DC;
  io_cfg.cs_gpio_num = (gpio_num_t)PIN_CS;
  io_cfg.pclk_hz = pclk_hz;
  io_cfg.lcd_cmd_bits = 8;
  io_cfg.lcd_param_bits = 8;
  io_cfg.spi_mode = 0;
  /* cs_ena_pretrans left at the driver default (0), exactly as
   * panel-dma-fw backend C — Build 1a bisect, see file header. */
  io_cfg.trans_queue_depth = 10;
  io_cfg.on_color_trans_done = lcd_done_cb;
  io_cfg.user_ctx = g_disp;
  ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &g_io));

  /* GPIO drive strength left at the driver defaults, exactly
   * as panel-dma-fw backend C — Build 1a bisect, see header. */

  static const uint8_t B6[]  = {0x80, 0x22, 0x3B};
#if PANEL_INIT_VENDOR
  /* QDtech vendor block (MSP3525/MSP3526 ST7796 IPS init),
   * verbatim as one unit — see the function header. */
  static const uint8_t C0[]  = {0xC0, 0x00};
  static const uint8_t E8[]  = {0x40, 0x8A, 0x1B, 0x1B, 0x23, 0x0A, 0xA5, 0x33};
  static const uint8_t E0V[] = {0xD2, 0x05, 0x08, 0x06, 0x05, 0x02, 0x2A,
                                0x44, 0x46, 0x39, 0x15, 0x15, 0x2D, 0x32};
  static const uint8_t E1V[] = {0x96, 0x08, 0x0C, 0x09, 0x09, 0x25, 0x2E,
                                0x43, 0x42, 0x35, 0x11, 0x11, 0x28, 0x2E};
#else
  /* LovyanGFX Panel_ST7796 list0 (set B), verbatim. */
  static const uint8_t E8[]  = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33};
  static const uint8_t E0B[] = {0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F,
                                0x54, 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B};
  static const uint8_t E1B[] = {0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B,
                                0x43, 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B};
#endif
  LCD_CMD1(0xF0, 0xC3, 0);            /* CSCON: enable extension part I */
  LCD_CMD1(0xF0, 0x96, 0);            /* CSCON: enable extension part II */
#if PANEL_INIT_VENDOR
  LCD_CMD1(0xB4, 0x02, 0);            /* INVCTR: 2-dot inversion (vendor) */
  LCD_CMD1(0xB7, 0xC6, 0);            /* EM: entry mode (vendor only) */
  LCD_CMDN(0xB6, B6, 0);              /* DFUNCTR (shared frame, as list0) */
  LCD_CMDN(0xE8, E8, 0);              /* DOCA (vendor bytes) */
  LCD_CMDN(0xC0, C0, 0);              /* PWCTR1 (vendor only) */
  LCD_CMD1(0xC1, 0x13, 0);            /* PWCTR2 (vendor) */
  LCD_CMD1(0xC2, 0xA7, 0);            /* PWCTR3 (same in both blocks) */
  LCD_CMD1(0xC5, 0x21, 120);          /* VMCTR: VCOM 1.125 V (vendor) */
  LCD_CMDN(0xE0, E0V, 0);             /* GMCTRP1 (vendor gamma) */
  LCD_CMDN(0xE1, E1V, 120);           /* GMCTRN1 (vendor gamma) */
#else
  LCD_CMD1(0xB4, 0x01, 0);            /* INVCTR: 1-dot inversion */
  LCD_CMDN(0xB6, B6, 0);              /* DFUNCTR */
  LCD_CMDN(0xE8, E8, 0);              /* DOCA */
  LCD_CMD1(0xC1, 0x06, 0);            /* PWCTR2 */
  LCD_CMD1(0xC2, 0xA7, 0);            /* PWCTR3 */
  LCD_CMD1(0xC5, 0x18, 120);          /* VMCTR (VCOM 0.90 V), list0 delay 120 */
  LCD_CMDN(0xE0, E0B, 0);             /* GMCTRP1 (set B gamma) */
  LCD_CMDN(0xE1, E1B, 120);           /* GMCTRN1, list0 delay 120 */
#endif
  LCD_CMD1(0xF0, 0x3C, 0);            /* CSCON: disable part I */
  LCD_CMD1(0xF0, 0x69, 0);            /* CSCON: disable part II */
  LCD_CMD1(0x3A, 0x55, 0);            /* COLMOD: RGB565 */
  LCD_CMD1(0x36, 0x08, 0);            /* MADCTL: rotation 0 | BGR */
  lcd_cmd(0x21, nullptr, 0, 0);       /* INVON */
  lcd_cmd(0x11, nullptr, 0, 130);     /* SLPOUT, list0 delay 130 */
  lcd_cmd(0x38, nullptr, 0, 0);       /* IDMOFF */
  lcd_cmd(0x29, nullptr, 0, 0);       /* DISPON */

  bl_set(bl_duty_from_byte(217));     /* backlight 85%, as the old setBrightness(217) */
}

/* --- touch: raw I2C FT6336 reader (panel-dma-fw's, shared there
 * by all backends). In this path the LovyanGFX device is never
 * initialized, so its FT5x06 driver cannot run; the raw reader
 * talks to the same chip at the same address on the same pins
 * (Wire: SDA 8, SCL 9 @400 kHz, INT 13, RST 14) and returns the
 * same native 320x480 coordinates the LGFX touch config maps. --- */
static void ft6336_init(void) {
  pinMode(PIN_T_RST, OUTPUT);
  digitalWrite(PIN_T_RST, HIGH); delay(5);
  digitalWrite(PIN_T_RST, LOW);  delay(20);       /* vendor reset: 1 -> 0 (20 ms) -> 1 */
  digitalWrite(PIN_T_RST, HIGH);
  pinMode(PIN_T_INT, INPUT);
  Wire.begin(PIN_T_SDA, PIN_T_SCL, 400000);
  delay(300);                                     /* vendor post-reset settle */
}

/* A failed I2C read does not indicate a lift. */
static panel_touch::Contact ft6336_read(uint16_t *px, uint16_t *py) {
  Wire.beginTransmission(0x38);
  Wire.write(0x02);                               /* TD_STATUS, then point 1 follows */
  if (Wire.endTransmission(false) != 0) return panel_touch::Contact::Error;
  if (Wire.requestFrom(0x38, 5) != 5) return panel_touch::Contact::Error;
  uint8_t b[5];
  for (int i = 0; i < 5; i++) b[i] = Wire.read();
  if ((b[0] & 0x0F) == 0) return panel_touch::Contact::Up;
  uint32_t x = (((uint32_t)b[1] & 0x0F) << 8) | b[2];
  uint32_t y = (((uint32_t)b[3] & 0x0F) << 8) | b[4];
  *px = (uint16_t)(x > 319 ? 319 : x);
  *py = (uint16_t)(y > 479 ? 479 : y);
  return panel_touch::Contact::Down;
}
#endif /* PANEL_FLUSH_ESP_LCD_DMA */

/* The one brightness actuator both paths share: the backlight
 * engine (and setup's boot level) speaks in a 0..255 byte; each
 * path applies it through its own driver. On the esp_lcd path
 * the byte becomes a 10-bit duty through the gamma-2.2 LUT
 * (bl_duty_from_byte, C4) — the single conversion point. */
static void panel_set_brightness(uint8_t b) {
#if PANEL_FLUSH_ESP_LCD_DMA
  bl_set(bl_duty_from_byte(b));
#else
  tft.setBrightness(b);
#endif
}

#if PANEL_FLUSH_ESP_LCD_DMA
static bool lcd_queue_band(lv_display_t *display, const lv_area_t *area, uint8_t *data, bool final_piece = true) {
  (void)final_piece;
  uint32_t pixels = lv_area_get_width(area) * lv_area_get_height(area);
  lv_draw_sw_rgb565_swap(data, pixels);
  uint8_t caset[4] = {(uint8_t)(area->x1 >> 8), (uint8_t)area->x1,
                      (uint8_t)(area->x2 >> 8), (uint8_t)area->x2};
  uint8_t raset[4] = {(uint8_t)(area->y1 >> 8), (uint8_t)area->y1,
                      (uint8_t)(area->y2 >> 8), (uint8_t)area->y2};
  esp_err_t err = esp_lcd_panel_io_tx_param(g_io, 0x2A, caset, 4);
  if (err == ESP_OK) err = esp_lcd_panel_io_tx_param(g_io, 0x2B, raset, 4);
  if (err != ESP_OK) {
    g_lcd_winfail++;
    static uint32_t last_err_log_ms = millis() - 1000;
    uint32_t now_ms = millis();
    if (now_ms - last_err_log_ms >= 1000) {
      last_err_log_ms = now_ms;
      Serial.printf("[panel-fw][lcd] window setup failed: %s; band dropped\n",
                    esp_err_to_name(err));
    }
    return false;  /* No color DMA was submitted. */
  }
#if PERF_LOG
  g_lcd_band_t0 = micros();
#if PANEL_FLUSH_ASYNC
  g_lcd_band_is_last = final_piece && lv_display_flush_is_last(display);
#endif
#endif
  (void)display;
  err = esp_lcd_panel_io_tx_color(g_io, 0x2C, data, pixels * 2);
  if (err != ESP_OK) lcd_restart("color submission failed", err);
  g_lcd_bands++;
  return true;
}

static void lcd_wait_for_dma(void) {
  if (xSemaphoreTake(g_lcd_done_sem, pdMS_TO_TICKS(100)) != pdTRUE)
    lcd_restart("DMA completion missing; draw buffer still owned by driver", ESP_ERR_TIMEOUT);
}

#if PANEL_FLUSH_ASYNC
// One outstanding transfer, even when a band produces several windows.
static bool lcd_dma_pending = false;
static menu_damage::History menu_history;
#if PERF_LOG
static uint32_t menu_input = 0, menu_sent = 0;
#endif

static void drain_dma() {
  if (lcd_dma_pending) {
    lcd_wait_for_dma();
    lcd_dma_pending = false;
  }
}

static void disp_flush_async(lv_display_t *display, const lv_area_t *area, uint8_t *data) {
#if PERF_LOG
  uint32_t t0 = micros();
#endif
  drain_dma();
  const int h = lv_area_get_height(area);
  const bool last = lv_display_flush_is_last(display);
  auto *screen = lv_screen_active();
  static bool full_redraw = false;
  if (area->y1 == 0 && lv_area_get_width(area) == SCR_W) full_redraw = true;
  const bool menu = screen == g_scr[SCR_SETTINGS] || screen == g_scr[SCR_ABOUT] ||
                    screen == g_scr[SCR_MENU];
  if (menu && area->x1 == 0 && lv_area_get_width(area) == SCR_W && h <= (int)BUF_LINES) {
    static_assert(SCR_W == menu_damage::width && SCR_H == menu_damage::height);
    constexpr int block = menu_damage::rows;
    menu_damage::Rect rects[2 * ((BUF_LINES + block - 1) / block)];
    int n = menu_history.pack(reinterpret_cast<uint16_t *>(data), area->y1, h, rects, full_redraw);
    // Keep a real frame-completion interrupt even for a black last band.
    if (!n && last) rects[n++] = {0, area->y1, 10, 1};
#if PERF_LOG
    if (!full_redraw) menu_input += SCR_W * h * 2;
#endif
    for (int i = 0; i < n; ++i) {
      const auto &r = rects[i];
      const lv_area_t window{r.x, r.y, r.x + r.w - 1, r.y + r.h - 1};
      drain_dma();
      lcd_dma_pending = lcd_queue_band(display, &window, data, i + 1 == n);
      if (!lcd_dma_pending) menu_history.forget(r.y, r.h);
      data += r.w * r.h * 2;
#if PERF_LOG
      if (!full_redraw && lcd_dma_pending) menu_sent += r.w * r.h * 2;
#endif
    }
  } else {
    menu_history.forget(area->y1, h);
    lcd_dma_pending = lcd_queue_band(display, area, data);
  }
  if (last) full_redraw = false;
#if PERF_LOG
  g_perf_xfer_total_us += micros() - t0;
#endif
}

static void disp_flush_wait(lv_display_t *display) {
  (void)display;
#if PERF_LOG
  uint32_t t0 = micros();
#endif
  drain_dma();
#if PERF_LOG
  g_perf_xfer_total_us += micros() - t0;
#endif
}

#if PERF_LOG
/* loop() hook: turn the ISR's frame-completion count into the
 * bookkeeping the serialized path does inside disp_flush.
 * perf_screen_done() measures to the moment it runs, so in
 * async mode the printed screen-change time overstates the
 * true redraw by the loop latency after the last band lands
 * (bounded by the loop's 20 ms cap); the per-band xfer figures
 * stay ISR-measured and exact in both modes. */
static void disp_async_perf_pump(void) {
  static uint32_t reported = 0;
  uint32_t done = g_async_frame_done;
  if (done != reported) {
    g_perf_win_frames += done - reported;
    reported = done;
    perf_screen_done();
  }
}
#endif
#else
static void disp_flush(lv_display_t *display, const lv_area_t *area, uint8_t *data) {
#if PERF_LOG
  uint32_t t0 = micros();
#endif
#if PANEL_HARDWARE_SCROLL
  const int32_t row_bytes = lv_area_get_width(area) * 2;
  bool submitted = false;
  for (int32_t y = area->y1; y <= area->y2;) {
    const auto span = panel_scroll::map_band(y, area->y2 - y + 1);
    const lv_area_t mapped{area->x1, span.first, area->x2, span.first + span.count - 1};
    const bool ok = lcd_queue_band(display, &mapped, data + (y - area->y1) * row_bytes);
    if (ok) lcd_wait_for_dma();
    panel_scroll::band_written(span.count * row_bytes, ok);
    submitted |= ok;
    y += span.count;
  }
#else
  bool submitted = lcd_queue_band(display, area, data);
  if (submitted) lcd_wait_for_dma();
#endif
#if PERF_LOG
  g_perf_xfer_total_us += micros() - t0;
  if (submitted && lv_display_flush_is_last(display)) {
    g_perf_win_frames++;
    perf_screen_done();   /* task context (B5): the ISR no longer calls into flash */
  }
#endif
  lv_display_flush_ready(display);
}
#endif /* PANEL_FLUSH_ASYNC */
#else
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
#endif /* PANEL_FLUSH_ESP_LCD_DMA */

#if PANEL_FLUSH_ESP_LCD_DMA
static QueueHandle_t touch_queue = nullptr;

static bool sample_touch(panel_touch::Filter &filter, panel_touch::Sample &sample) {
  uint16_t x = 0, y = 0;
  const auto contact = ft6336_read(&x, &y);
  return filter.update(contact, millis(), x, y, sample);
}

static void touch_sampler_task(void *) {
  panel_touch::Filter filter;
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    panel_touch::Sample sample;
    if (sample_touch(filter, sample) && xQueueSend(touch_queue, &sample, 0) != pdPASS) {
      // On overflow, cancel the current press and wait for a real lift.
      // Stale movement must never become a tap after the queue fills.
      filter.cancel(millis(), sample);
      xQueueReset(touch_queue);
      xQueueSend(touch_queue, &sample, 0);
    }
    if (xTaskDelayUntil(&next, pdMS_TO_TICKS(panel_touch::kSampleMs)) == pdFALSE)
      next = xTaskGetTickCount();
  }
}

static void start_touch_sampler() {
  touch_queue = xQueueCreate(64, sizeof(panel_touch::Sample));
  if (touch_queue && xTaskCreate(touch_sampler_task, "panel-touch", 3072,
                                nullptr, 2, nullptr) == pdPASS) {
    Serial.println("[touch] background sampling ready");
    return;
  }
  if (touch_queue) vQueueDelete(touch_queue);
  touch_queue = nullptr;
  Serial.println("[touch] background sampler unavailable; using inline reads");
}
#endif

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data) {
#if PANEL_FLUSH_ESP_LCD_DMA
  static panel_touch::Sample last{};
  static panel_touch::Filter inline_filter;
  static panel_touch::TapGate tap_gate;
  panel_touch::Sample next;
  const bool fresh = touch_queue ? xQueueReceive(touch_queue, &next, 0) == pdPASS
                                 : sample_touch(inline_filter, next);
  if (fresh) {
    tap_gate.update(next, lv_indev_get_scroll_obj(indev) != nullptr);
    ui_set_menu_tap_allowed(tap_gate.allowed());
    last = next;
    if (next.cancelled) lv_indev_wait_release(indev);
    data->timestamp = next.at;
    data->continue_reading = touch_queue && uxQueueMessagesWaiting(touch_queue) > 0;
  }
  data->state = last.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  data->point.x = last.x;
  data->point.y = last.y;
#else
  (void)indev;
  uint16_t x = 0, y = 0;
  if (tft.getTouch(&x, &y)) {
    data->state = LV_INDEV_STATE_PRESSED;
    data->point.x = x;
    data->point.y = y;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
#endif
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

char g_pin_code[5]{};
bool pin_code_save(const char *code) {
  if (!code || (*code && !panel_pin::valid(code))) return false;
  if (!prefs.begin("panel", false)) return false;
  const char *record = *code ? code : panel_pin::kDisabled;
  const bool saved = prefs.putString(panel_pin::kKey, record) == strlen(record);
  prefs.end();
  if (!saved) return false;
  snprintf(g_pin_code, sizeof(g_pin_code), "%s", code);
  S.pin_enabled = *code != '\0';
  return true;
}

static bool factory_reset_pending;
void panel_request_factory_reset(void) { factory_reset_pending = true; }

template <typename T>
struct PersistField {
  const char *key;
  T PanelState::*member;
  T saved{};
};
static PersistField<int> int_settings[] = {
  {"mode", &PanelState::ui_mode}, {"fan", &PanelState::fan_mode}, {"circ", &PanelState::circ_min},
  {"hsp", &PanelState::heat_sp}, {"csp", &PanelState::cool_sp},
  {"hh", &PanelState::home_h}, {"hc", &PanelState::home_c},
  {"ah", &PanelState::away_h}, {"ac", &PanelState::away_c},
  {"sh", &PanelState::sleep_h}, {"sc", &PanelState::sleep_c},
  {"dh", &PanelState::day_h}, {"dc", &PanelState::day_c},
  {"eh", &PanelState::eve_h}, {"ec", &PanelState::eve_c},
  {"nh", &PanelState::night_h}, {"nc", &PanelState::night_c},
  {"prof", &PanelState::profiles_on}, {"vac", &PanelState::vac_on},
  {"vd", &PanelState::vac_days}, {"vh", &PanelState::vac_h}, {"vc", &PanelState::vac_c},
  {"ref", &PanelState::ref_source}, {"bauto", &PanelState::bright_auto},
  {"night", &PanelState::night_mode}, {"snd", &PanelState::snd_touch},
  {"vol", &PanelState::vol_pct},
  {"tauto", &PanelState::time_auto}, {"t12h", &PanelState::time_12h},
  {"units", &PanelState::units_c},
  {"wdnh", &PanelState::wd_noheat}, {"wdlg", &PanelState::wd_long},
  {"alow", &PanelState::alert_low}, {"ahum", &PanelState::alert_hum},
};
static PersistField<float> float_settings[] = {
  {"bman", &PanelState::bright_man}, {"filt", &PanelState::filter_hours},
  {"cal", &PanelState::sht40_cal_offset},
};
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
  const bool opened = prefs.begin("panel", true);
  if (!opened) Serial.printf("[cp] NVS settings unavailable; using defaults\n");
  for (auto &f : int_settings) {
    if (opened) S.*f.member = prefs.getInt(f.key, S.*f.member);
    f.saved = S.*f.member;
  }
  for (auto &f : float_settings) {
    if (opened) S.*f.member = prefs.getFloat(f.key, S.*f.member);
    f.saved = S.*f.member;
  }
  if (opened) {
    char record[5]{}, legacy_code[5]{};
    const bool has_record = prefs.isKey(panel_pin::kKey);
    bool legacy_enabled = false, legacy_has_code = false;
    if (has_record) {
      prefs.getString(panel_pin::kKey, record, sizeof(record));
    } else {
      legacy_enabled = prefs.getInt("pin", 0) != 0;
      legacy_has_code = prefs.isKey("pincode");
      if (legacy_has_code) prefs.getString("pincode", legacy_code, sizeof(legacy_code));
    }
    snprintf(g_pin_code, sizeof(g_pin_code), "%s",
             panel_pin::restore(has_record, record, legacy_enabled, legacy_has_code, legacy_code));
    S.pin_enabled = g_pin_code[0] != '\0';
    prefs.end();
  }
  /* circ_min is a fixed option set, not an array index. */
  nvs_clamp("ui_mode", S.ui_mode, 0, 3, 0);              /* -> Off */
  nvs_clamp("fan_mode", S.fan_mode, 0, 3, 0);            /* -> Auto */
  nvs_clamp("ref_source", S.ref_source, 0, BLE_SLOT_COUNT + 1, 3);
  nvs_clamp("time_auto", S.time_auto, 0, 1, 1);          /* -> Auto (internet) */
  nvs_clamp("time_12h", S.time_12h, 0, 1, 1);            /* -> 12-hour */
  nvs_clamp("units_c", S.units_c, 0, 1, 0);              /* -> Fahrenheit */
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
 * new policy: setpoint heat 50..85, cool ..99; the >= 3 F pair
 * deadband binds only in Auto (owner rule, 2026-12-07), so the
 * manual and vacation pairs are reconciled at load only when the
 * saved mode is Auto, while the stored profile pairs keep the
 * pair rule (they are edited as pairs, not per-mode);
 * vac_days 1..30; vol 0..100 %; brightness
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
/* Live pairs (manual, vacation): each setpoint is always
 * range-clamped on its own; the >= 3 F gap is reconciled only
 * when the saved mode is Auto — the same one-shot rule the mode
 * switch applies (raise cool to heat + 3; if that would exceed
 * cool's max, lower heat to cool - 3 instead). In single modes a
 * pair saved from the free steppers must survive a reboot
 * untouched. */
static void nvs_pair_auto(const char *hf, int &h, const char *cf, int &c) {
  nvs_range(hf, h, 50, 85);
  nvs_range(cf, c, 50, 99);
  if (S.ui_mode != 3 || c >= h + 3) return;
  if (h + 3 <= 99) {
    Serial.printf("[cp] NVS validate: %s=%d -> %d (Auto deadband over %s=%d)\n",
                  cf, c, h + 3, hf, h);
    c = h + 3;
  } else {
    Serial.printf("[cp] NVS validate: %s=%d -> %d (Auto deadband under %s=%d)\n",
                  hf, h, c - 3, cf, c);
    h = c - 3;
  }
}
static void validate_state(void) {
  nvs_pair_auto("heat_sp", S.heat_sp, "cool_sp", S.cool_sp);
  nvs_pair("home_h", S.home_h, "home_c", S.home_c);
  nvs_pair("away_h", S.away_h, "away_c", S.away_c);
  nvs_pair("sleep_h", S.sleep_h, "sleep_c", S.sleep_c);
  nvs_pair("day_h", S.day_h, "day_c", S.day_c);
  nvs_pair("eve_h", S.eve_h, "eve_c", S.eve_c);
  nvs_pair("night_h", S.night_h, "night_c", S.night_c);
  nvs_pair_auto("vac_h", S.vac_h, "vac_c", S.vac_c);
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
  bool opened = false;
  auto open = [&opened]() {
    if (!opened) {
      opened = prefs.begin("panel", false);
      if (!opened) Serial.printf("[cp] NVS save: prefs.begin failed; will retry\n");
    }
    return opened;
  };
  for (auto &f : int_settings) {
    const int value = S.*f.member;
    if (value == f.saved) continue;
    if (!open()) return;
    if (prefs.putInt(f.key, value)) f.saved = value;
    else Serial.printf("[cp] NVS save: %s failed; will retry\n", f.key);
  }
  for (auto &f : float_settings) {
    const float value = S.*f.member;
    if (value == f.saved) continue;
    if (!open()) return;
    if (prefs.putFloat(f.key, value)) f.saved = value;
    else Serial.printf("[cp] NVS save: %s failed; will retry\n", f.key);
  }
  if (opened) prefs.end();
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
    panel_set_brightness(tgt_byte);
  }
}

/* ================= bench counters (YAML 60 s interval) =================
 * The time-profile boundary switching from the same YAML interval
 * needs a valid clock and stays inert in this build.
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

#if LV_USE_LOG
/* LVGL log sink (B4): LVGL formats the line, Serial owns the
 * channel — same "[panel-fw]" stream as everything else. */
static void lvgl_log_cb(lv_log_level_t level, const char *buf) {
  (void)level;
  Serial.print(buf);
}
#endif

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

/* Flash size as the running layout sees it: the end offset of
 * the furthest partition in the table, rounded up to whole MB.
 * ESP.getFlashChipSize() only decodes the JEDEC ID capacity
 * byte — on the bench board the ID claims 16 MB while the die
 * is really 8 MB (the bootloader refused a partition ending
 * past 0x800000), so the banner prints the layout number, not
 * the ID's claim. Same rule as the SPI clock line: print the
 * measurement, not the request. */
static uint32_t flash_layout_mb(void) {
  uint32_t end_max = 0;
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY,
                                                   ESP_PARTITION_SUBTYPE_ANY, nullptr);
  for (; it; it = esp_partition_next(it)) {
    const esp_partition_t *p = esp_partition_get(it);
    uint32_t end = p->address + p->size;
    if (end > end_max) end_max = end;
  }
  esp_partition_iterator_release(it);
  return (end_max + (1024u * 1024u - 1u)) / (1024u * 1024u);
}

void setup(void) {
  /* A5 (review 2026-12-08): 921600 baud with a 2 KB TX buffer —
   * at 115200 the PERF_LOG lines themselves ate the frame
   * budget they were measuring. monitor_speed in platformio.ini
   * matches. setTxBufferSize must precede begin(). */
  Serial.setTxBufferSize(2048);
  Serial.begin(921600);
  delay(200);
  /* Boot checkpoints: the reset reason prints first (panic vs
   * watchdog vs brownout), then a [cp] line after every init
   * stage (plus one per screen inside build_all_screens), so a
   * crash or hang localizes from a single monitor log. */
  Serial.printf("[panel-fw] boot — panel-fw build %d (LVGL9, display: %s, SPI %u.%u MHz, init: %s, no ESPHome), built %s %s\n",
                PANEL_FW_BUILD,
                PANEL_FLUSH_ESP_LCD_DMA ? "esp_lcd DMA" : "LovyanGFX sync",
                (unsigned)(((PANEL_LCD_SPI_HZ + 50000u) / 100000u) / 10u),
                (unsigned)(((PANEL_LCD_SPI_HZ + 50000u) / 100000u) % 10u),
#if PANEL_FLUSH_ESP_LCD_DMA
                PANEL_INIT_VENDOR ? "QDtech vendor" : "LovyanGFX list0",
#else
                "LovyanGFX internal",
#endif
                __DATE__, __TIME__);
  Serial.printf("[panel-fw][cp] reset reason: %d (%s) (1=poweron 3=sw 4=panic 5=int-wdt 6=task-wdt 7=wdt 9=brownout)\n",
                (int)esp_reset_reason(), reset_reason_str());
  Serial.printf("[panel-fw] chip %s rev %d, flash %u MB, psram %u MB\n",
                ESP.getChipModel(), ESP.getChipRevision(),
                (unsigned)flash_layout_mb(),
                (unsigned)(ESP.getPsramSize() / (1024 * 1024)));

#if PANEL_FLUSH_ESP_LCD_DMA
  bl_ledc_init();                        /* GPIO11 PWM ready, duty 0 until panel init */
  ft6336_init();                         /* touch: raw FT6336 on Wire (SDA 8, SCL 9) */
  Serial.printf("[panel-fw] LCD pins SCK=%d MOSI=%d CS=%d DC=%d RST=%d LED=%d\n",
                PIN_SCK, PIN_MOSI, PIN_CS, PIN_DC, PIN_RST, PIN_LED);
  Serial.printf("[panel-fw][cp] backlight+touch ready (esp_lcd path; panel IO after display create)\n");
#else
  tft.init();
  Serial.printf("[panel-fw][cp] display init done\n");
  tft.setRotation(0);                    /* portrait 320x480, connector on top.
                                          * If the panel comes up rotated 180 deg,
                                          * this becomes setRotation(2) — one digit. */
  tft.setBrightness(0);                  /* first frame is drawn before lighting */
  Serial.printf("[panel-fw] panel %ldx%ld rotation %d\n",
                (long)tft.width(), (long)tft.height(), tft.getRotation());
#endif

  lv_init();
  lv_tick_set_cb(tick_millis_cb);
#if LV_USE_LOG
  lv_log_register_print_cb(lvgl_log_cb);
#endif
  Serial.printf("[panel-fw][cp] lv_init done\n");

#if PANEL_FLUSH_ESP_LCD_DMA
  g_disp = lv_display_create(SCR_W, SCR_H);
#else
  g_disp = lv_display_create(tft.width(), tft.height());
#endif
#if PANEL_FLUSH_ESP_LCD_DMA && PANEL_FLUSH_ASYNC
  lv_display_set_flush_cb(g_disp, disp_flush_async);
  lv_display_set_flush_wait_cb(g_disp, disp_flush_wait);
#else
  lv_display_set_flush_cb(g_disp, disp_flush);
#endif
#if PANEL_FLUSH_ESP_LCD_DMA
  esp_panel_init(PANEL_LCD_SPI_HZ);      /* needs g_disp: the done callback's user_ctx */
  Serial.printf("[panel-fw][cp] display init done\n");
  Serial.printf("[panel-fw] panel %ux%u rotation 0 (esp_lcd DMA %s flush, SPI %u.%u MHz)\n",
                (unsigned)SCR_W, (unsigned)SCR_H,
                PANEL_FLUSH_ASYNC ? "async" : "serialized",
                (unsigned)(((PANEL_LCD_SPI_HZ + 50000u) / 100000u) / 10u),
                (unsigned)(((PANEL_LCD_SPI_HZ + 50000u) / 100000u) % 10u));
#endif
  /* Partial draw buffers in internal (DMA-capable) RAM.
   * They MUST land in internal SRAM (never PSRAM): the SPI DMA
   * reads them while the panel clocks data out, and PSRAM
   * bandwidth/latency over the Dupont bench wiring is the other
   * half of the right-edge garbage story. Serialized flush: ONE
   * 40-line buffer — disp_flush waits for its own completion
   * before returning, so LVGL never renders into a second
   * buffer concurrently (a second buffer there was dead
   * weight, dropped 2026-12-07). Async flush: TWO 20-line
   * buffers, the same 25 600 B total, split so LVGL renders
   * one while the DMA sends the other. Prove the placement in
   * the boot log; a failed allocation is fatal here, not a
   * silent NULL handed to LVGL. */
  static uint8_t *buf1 = (uint8_t *)heap_caps_malloc(SCR_W * BUF_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#if PANEL_FLUSH_ESP_LCD_DMA && PANEL_FLUSH_ASYNC
  static uint8_t *buf2 = (uint8_t *)heap_caps_malloc(SCR_W * BUF_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  Serial.printf("[panel-fw][cp] draw buffers: buf1 %p buf2 %p internal=%d/%d (%u bytes each, async pair)\n",
                (void *)buf1, (void *)buf2,
                buf1 ? (int)esp_ptr_internal(buf1) : -1,
                buf2 ? (int)esp_ptr_internal(buf2) : -1,
                (unsigned)(SCR_W * BUF_LINES * 2));
  if (!buf1 || !buf2) {
#else
  Serial.printf("[panel-fw][cp] draw buffer: buf1 %p internal=%d (%u bytes, single)\n",
                (void *)buf1, buf1 ? (int)esp_ptr_internal(buf1) : -1,
                (unsigned)(SCR_W * BUF_LINES * 2));
  if (!buf1) {
#endif
    Serial.printf("[panel-fw][FATAL] draw buffer allocation failed — restarting in 2 s\n");
    Serial.flush();
    delay(2000);
    ESP.restart();
  }
#if PANEL_FLUSH_ESP_LCD_DMA && PANEL_FLUSH_ASYNC
  lv_display_set_buffers(g_disp, buf1, buf2, SCR_W * BUF_LINES * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);
#else
  lv_display_set_buffers(g_disp, buf1, NULL, SCR_W * BUF_LINES * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);
#endif

  // Record the running image only after startup finishes so an interrupted
  // first boot still shows the update screen on the next attempt.
  const auto &image_id = esp_app_get_description()->app_elf_sha256;
  uint8_t previous_image[sizeof(image_id)] = {};
  bool known_image = false;
  if (prefs.begin("panel", true)) {
    known_image = prefs.getBytesLength("boot_image") == sizeof(previous_image) &&
                  prefs.getBytes("boot_image", previous_image, sizeof(previous_image)) ==
                      sizeof(previous_image);
    prefs.end();
  }
  const bool new_firmware = known_image && memcmp(previous_image, image_id, sizeof(image_id)) != 0;
  startup_screen_show(new_firmware);
  startup_screen_progress(20, "Loading settings");
  S.bright_cur = 217.0f / 255.0f;
  panel_set_brightness(217);

  load_state();
  validate_state();
  Serial.printf("[panel-fw][cp] state loaded\n");

  startup_screen_progress(35, "Starting Wi-Fi and Bluetooth");
  net_init();
  clock_set_source_auto(S.time_auto != 0);
  Serial.printf("[panel-fw][cp] net ready\n");
  ble_init();

  startup_screen_progress(50, "Checking sensors");
  wire1_begin();
  tsl_probe();
  Serial.printf("%s\n", g_tsl_ok ? "[panel-fw][cp] aux bus ready"
                                  : "[panel-fw][cp] aux bus ready (TSL2591 absent)");

  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_read);
  lv_indev_set_scroll_limit(indev, panel_touch::kScrollThreshold);
  lv_timer_set_period(lv_indev_get_read_timer(indev), panel_touch::kSampleMs);

  Serial.printf("[panel-fw][cp] display+buffers+indev ready, building screens\n");
  startup_screen_progress(60, "Preparing screens");
  if (!build_all_screens(true)) {
    startup_screen_progress(60, "Startup failed. Restarting...");
    /* A missing screen would crash or strand the UI later; stop
     * here with the failing screen already named by the builder.
     * Restart rather than hang (B4 closure, 2026-12-07): a hung
     * panel is a black screen until someone power-cycles it,
     * while a restart at least retries with a clean heap and
     * leaves the FATAL line in the boot log. */
    Serial.printf("[panel-fw][FATAL] screen build incomplete — restarting in 2 s\n");
    Serial.flush();
    delay(2000);
    ESP.restart();
  }
  Serial.printf("[panel-fw][cp] all screens built\n");
#if PANEL_FLUSH_ESP_LCD_DMA && !PANEL_FLUSH_ASYNC && PANEL_HARDWARE_SCROLL
  panel_scroll::attach(g_disp, g_io, g_settings_scroll_list, g_about_scroll_list);
#endif
  startup_screen_progress(100, "Ready");
  delay(180);
  lv_screen_load(g_scr[SCR_MAIN]);
  startup_screen_remove();
  Serial.printf("[panel-fw][cp] main screen loaded\n");
  refresh_ui(true);
  Serial.printf("[panel-fw][cp] first refresh done\n");
  if (!known_image || new_firmware) {
    if (prefs.begin("panel", false)) {
      if (prefs.putBytes("boot_image", image_id, sizeof(image_id)) != sizeof(image_id))
        Serial.println("[panel-fw] Could not save boot image ID");
      prefs.end();
    } else {
      Serial.println("[panel-fw] Could not open NVS for boot image ID");
    }
  }
  backlight_tick();
#if PANEL_FLUSH_ESP_LCD_DMA
  start_touch_sampler();
#endif
  Serial.printf("[panel-fw] UI ready, free heap %u, free psram %u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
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
  if (factory_reset_pending) {
    factory_reset_pending = false;
    if (!panel_factory_reset()) factory_reset_failed();
    return;
  }
#if PANEL_FLUSH_ESP_LCD_DMA && !PANEL_FLUSH_ASYNC && PANEL_HARDWARE_SCROLL
  panel_scroll::report(now);
#endif
#if PERF_LOG
#if PANEL_FLUSH_ESP_LCD_DMA && PANEL_FLUSH_ASYNC
  disp_async_perf_pump();       /* async: frame completions land in the ISR; record them here, in task context */
#endif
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
#if PANEL_FLUSH_ESP_LCD_DMA && PANEL_FLUSH_ASYNC
    if (menu_input) {
      Serial.printf("[perf-menu] %u / %u bytes sent (partial menu redraws)\n",
                    (unsigned)menu_sent, (unsigned)menu_input);
      menu_sent = menu_input = 0;
    }
#endif
    Serial.printf("[perf] 5s: xfer avg %u us max %u us (%u bands), handler avg %u us max %u us (%u calls), render avg %u us max %u us, frames %u\n",
                  g_perf_win_bands ? (unsigned)(g_perf_win_xfer_sum / g_perf_win_bands) : 0,
                  (unsigned)g_perf_win_xfer_max, (unsigned)g_perf_win_bands,
                  g_perf_win_hdl_calls ? (unsigned)(g_perf_win_hdl_sum / g_perf_win_hdl_calls) : 0,
                  (unsigned)g_perf_win_hdl_max, (unsigned)g_perf_win_hdl_calls,
                  g_perf_win_hdl_calls ? (unsigned)(g_perf_win_rnd_sum / g_perf_win_hdl_calls) : 0,
                  (unsigned)g_perf_win_rnd_max, (unsigned)g_perf_win_frames);
    g_perf_win_xfer_sum = 0;   /* separate stores: these three are volatile */
    g_perf_win_xfer_max = 0;
    g_perf_win_bands = 0;
    g_perf_win_hdl_sum = g_perf_win_hdl_max = g_perf_win_hdl_calls = 0;
    g_perf_win_rnd_sum = g_perf_win_rnd_max = 0;
    g_perf_win_frames = 0;
  }
#endif

  sht_cycle(now);

  /* Wi-Fi / weather state machine (net.cpp): async scan and
   * connect polls plus the 30-minute fetch cadence. Runs
   * every pass; each pass does at most one short step. */
  net_loop();
  panel_update_loop(lv_screen_active() == g_scr[SCR_UPDATE]);

  /* BLE room sensors: merge scan results, pace refresh scans.
   * Runs every pass; a scan only starts when the Wi-Fi radio
   * is not scanning or connecting (see ble_sensors.cpp). */
  ble_loop(now);

  static int last_wifi_state = WIFI_UI_IDLE;
  static bool last_link = false;
  static bool last_scan_failed = false;
  static uint32_t last_scan_gen = 0;
  const bool periodic_refresh = now - t_refresh >= 1000;
  if (last_wifi_state != g_wifi_state || last_link != g_wifi_connected ||
      last_scan_failed != g_scan_failed || last_scan_gen != g_scan_gen) {
    last_wifi_state = g_wifi_state;
    last_link = g_wifi_connected;
    last_scan_failed = g_scan_failed;
    last_scan_gen = g_scan_gen;
    lv_obj_t *screen = lv_screen_active();
    if (!periodic_refresh && (screen == g_scr[SCR_WIFI] || screen == g_scr[SCR_WIFINETS] ||
                              screen == g_scr[SCR_ABOUT] || screen == g_scr[SCR_MENU]))
      refresh_ui(false);
  }

  if (periodic_refresh) {
    t_refresh = now;
    refresh_ui(false);
    /* A6 (review 2026-12-08): a settings change used to reach
     * NVS within a second — potentially mid-gesture, where the
     * flash write can stall a frame. Save once the UI has been
     * idle for 1.5 s, with a 30 s ceiling so a change is never
     * held longer than that even if the user keeps touching. */
    static uint32_t t_last_save = 0;
    bool ui_idle = g_disp && lv_display_get_inactive_time(g_disp) > 1500;
    if (ui_idle || now - t_last_save > 30000) {
      t_last_save = now;
      save_state_if_changed();
    }
  }
  /* Self-healing redraw (build 28): the ST7796 link has no
   * framing or checksums, so one electrically corrupted band
   * would otherwise sit on a static screen forever. While the
   * panel is idle, repaint the whole active screen every
   * 30 s — identical pixels, ~92 ms of wire time at 26.7 MHz,
   * invisible in practice — so any garbled band heals itself
   * within half a minute. Never while the user is touching. */
  {
    static uint32_t t_heal = 0;
    if (now - t_heal >= 30000 && g_disp &&
        lv_display_get_inactive_time(g_disp) > 5000) {
      t_heal = now;
      lv_obj_invalidate(lv_screen_active());
      g_lcd_heals++;
    }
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
    /* Stack low-water mark and largest internal block: a creeping
     * stack or a shrinking block in the bench log flags a leak or
     * fragmentation long before an allocation fails. */
    constexpr uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    constexpr uint32_t dma = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;
    constexpr uint32_t psram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    Serial.printf("[panel-fw][hb] int %u/%u, dma %u/%u, psram %u/%u free/largest, "
                  "up %u s, screen %d, sht40 %s, loop stack min free %u, "
                  "lcd bands %u winfail %u heal %u\n",
                  (unsigned)heap_caps_get_free_size(internal),
                  (unsigned)heap_caps_get_largest_free_block(internal),
                  (unsigned)heap_caps_get_free_size(dma),
                  (unsigned)heap_caps_get_largest_free_block(dma),
                  (unsigned)heap_caps_get_free_size(psram),
                  (unsigned)heap_caps_get_largest_free_block(psram),
                  (unsigned)g_uptime_s, act_idx, sht_stat_str(g_sht_stat),
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr),
                  (unsigned)g_lcd_bands, (unsigned)g_lcd_winfail,
                  (unsigned)g_lcd_heals);
  }

  /* idle 60 s -> standby (YAML lvgl on_idle) */
  if (g_disp && lv_display_get_inactive_time(g_disp) > 60000
      && lv_screen_active() != g_scr[SCR_STANDBY]
      && lv_screen_active() != g_scr[SCR_UPDATE]) {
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
