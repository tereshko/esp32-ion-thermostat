/* Host renderer for the real panel-fw UI.
 *
 * It links the production src/ui.cpp and every production font in
 * src/fonts/, creates a software-only 320x480 LVGL display, calls the
 * production build_all_screens(), and writes the resulting RGB565
 * framebuffer to PNG files. No panel code is copied here. */

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <png.h>

#include "ui.h"

SerialClass Serial;
EspClass ESP;

char g_pin_code[5] = "1234";
float g_temp_c = NAN;
float g_hum = NAN;
float g_lux = NAN;
bool g_tsl_ok = false;
uint32_t g_uptime_s = 7 * 60;

void pin_code_save(const char *code) {
  if (code) std::strncpy(g_pin_code, code, sizeof(g_pin_code) - 1);
  g_pin_code[sizeof(g_pin_code) - 1] = '\0';
}

static const auto kStart = std::chrono::steady_clock::now();

uint32_t millis() {
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - kStart);
  return static_cast<uint32_t>(elapsed.count());
}

uint32_t micros() {
  const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now() - kStart);
  return static_cast<uint32_t>(elapsed.count());
}

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 480;

uint16_t draw_buffer[kWidth * kHeight];
uint16_t framebuffer[kWidth * kHeight];
lv_display_t *display = nullptr;

void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  (void)disp;
  (void)area;
  /* The display is configured for full-frame rendering, so px_map is
   * the complete 320x480 RGB565 frame whenever LVGL flushes it. */
  std::memcpy(framebuffer, px_map, sizeof(framebuffer));
  lv_display_flush_ready(disp);
}

bool write_png(const std::string &path) {
  FILE *fp = std::fopen(path.c_str(), "wb");
  if (!fp) {
    std::perror(path.c_str());
    return false;
  }

  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  png_infop info = png ? png_create_info_struct(png) : nullptr;
  if (!png || !info) {
    std::fclose(fp);
    return false;
  }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_write_struct(&png, &info);
    std::fclose(fp);
    return false;
  }

  png_init_io(png, fp);
  png_set_IHDR(png, info, kWidth, kHeight, 8, PNG_COLOR_TYPE_RGB,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, info);

  uint8_t row[kWidth * 3];
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      const uint16_t px = framebuffer[y * kWidth + x];
      row[x * 3 + 0] = static_cast<uint8_t>(((px >> 11) & 0x1f) * 255 / 31);
      row[x * 3 + 1] = static_cast<uint8_t>(((px >> 5) & 0x3f) * 255 / 63);
      row[x * 3 + 2] = static_cast<uint8_t>((px & 0x1f) * 255 / 31);
    }
    png_write_row(png, row);
  }
  png_write_end(png, nullptr);
  png_destroy_write_struct(&png, &info);
  std::fclose(fp);
  return true;
}

bool render_screen(int idx, const std::string &path) {
  lv_screen_load(g_scr[idx]);
  refresh_ui(true);
  lv_obj_invalidate(lv_screen_active());
  lv_timer_handler();
  lv_refr_now(display);
  if (!write_png(path)) return false;
  std::printf("wrote %s\n", path.c_str());
  return true;
}

}  // namespace

int main(int argc, char **argv) {
  const std::string out_dir = argc > 1 ? argv[1] : "out";

  lv_init();
  /* Frozen LVGL tick: the SCROLL_CIRCULAR marquee animations
   * advance on this clock, so with a wall-clock tick every
   * render landed the scrolling labels at a different offset
   * and frame diffs across builds were meaningless on the
   * marquee screens (measured: ~13k differing pixels between
   * two renders of the SAME tree). A constant tick pins every
   * animation at offset 0 and makes the frames reproducible;
   * render_screen() forces the draw with lv_refr_now(), so no
   * timer needs to fire for a frame to come out. */
  lv_tick_set_cb([]() -> uint32_t { return 100000; });

  display = lv_display_create(kWidth, kHeight);
  if (!display) return 1;
  lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer),
                         LV_DISPLAY_RENDER_MODE_FULL);
  lv_display_set_flush_cb(display, flush_cb);

  if (!build_all_screens()) {
    std::fprintf(stderr, "build_all_screens() failed\n");
    return 2;
  }

  if (!render_screen(SCR_MAIN, out_dir + "/main.png")) return 3;
  /* Single (Heat) Adjust layout at the widest two digits: the
   * owner's stepper-overlap check (2026-12-08) — the Ø64 steppers
   * must clear "88" with a visible gap on both sides. */
  S.heat_sp = 88;
  if (!render_screen(SCR_ADJUST, out_dir + "/adjust_single.png")) return 20;
  /* The owner's Heat/Cool spacing check is the Adjust screen's dual
   * (Auto) layout, so render that production state rather than the
   * boot state's single Heat layout. */
  S.ui_mode = 3;
  if (!render_screen(SCR_ADJUST, out_dir + "/temperature.png")) return 4;
  if (!render_screen(SCR_ABOUT, out_dir + "/about.png")) return 5;
  /* Extra frames for the name/value row one-line pass (2026-12-07):
   * every screen whose rows pair a name label with a value label,
   * so the wrap-spill defect can be checked frame by frame. */
  if (!render_screen(SCR_MENU, out_dir + "/menu.png")) return 6;
  if (!render_screen(SCR_SENSORS, out_dir + "/sensors.png")) return 7;
  if (!render_screen(SCR_SETTINGS, out_dir + "/settings.png")) return 8;
  if (!render_screen(SCR_STATS, out_dir + "/stats.png")) return 9;
  if (!render_screen(SCR_SYSTEM, out_dir + "/system.png")) return 10;
  if (!render_screen(SCR_COMFORT, out_dir + "/comfort.png")) return 11;
  if (!render_screen(SCR_WIFI, out_dir + "/wifi.png")) return 12;
  if (!render_screen(SCR_WEATHER, out_dir + "/weather.png")) return 13;
  if (!render_screen(SCR_BRIGHTNESS, out_dir + "/brightness.png")) return 14;
  if (!render_screen(SCR_VOLUME, out_dir + "/volume.png")) return 15;
  if (!render_screen(SCR_VACATION, out_dir + "/vacation.png")) return 16;
  if (!render_screen(SCR_REMINDERS, out_dir + "/reminders.png")) return 17;
  /* Fan Mode segmented control check (owner defect 2026-12-08):
   * both selection states, so the Auto/On labels can be inspected
   * at pixel level in the selected and unselected halves. */
  S.fan_mode = 0;
  if (!render_screen(SCR_FAN, out_dir + "/fan.png")) return 18;
  S.fan_mode = 1;
  if (!render_screen(SCR_FAN, out_dir + "/fan_on.png")) return 19;
  /* Voice screen check (2026-12-09): the volume slider the
   * owner approved as a one-off exception lives only here, so
   * the frame set needs the screen to inspect it. */
  if (!render_screen(SCR_VOICE, out_dir + "/voice.png")) return 21;
  /* Profile editor check (2026-12-09): the Heat/Cool pair
   * block's vertical centering is measured on this frame, so
   * the frame set needs the screen. */
  if (!render_screen(SCR_PROFEDIT, out_dir + "/profedit.png")) return 22;
  return 0;
}
