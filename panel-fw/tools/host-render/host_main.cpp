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
#include <cstdlib>
#include <cstring>
#include <string>
#include <ctime>
#include <sys/time.h>

#include <png.h>

#include "ui.h"
#include "net.h"
#include "ble_sensors.h"

SerialClass Serial;
EspClass ESP;

/* LVGL is configured for a custom allocator. On the panel the
 * implementation in src/main.cpp allocates LVGL objects from
 * PSRAM; the host has no separate PSRAM heap, so the same core
 * symbols use the host C allocator here. */
extern "C" {
void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *, size_t) { return nullptr; }
void lv_mem_remove_pool(lv_mem_pool_t) {}
void *lv_malloc_core(size_t size) { return std::malloc(size); }
void *lv_realloc_core(void *p, size_t new_size) {
  if (!p) return std::malloc(new_size);
  if (new_size == 0) {
    std::free(p);
    return nullptr;
  }
  return std::realloc(p, new_size);
}
void lv_free_core(void *p) { std::free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *) {}
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
}

char g_pin_code[5]{};
bool pin_store_ok = true;
int factory_reset_requests = 0;
float g_temp_c = NAN;
float g_hum = NAN;
float g_lux = NAN;
bool g_tsl_ok = false;
uint32_t g_uptime_s = 7 * 60;

/* ---- net stubs (harness only) ----
 * The firmware's net.cpp needs a radio; the harness defines
 * the same globals + commands with canned data so the Wi-Fi
 * list, password keypad and weather screens can be framed:
 * four networks (one open, one with a 31-char SSID to prove
 * the CLIP path) and a full weather reading for ZIP 10301. */
int g_wifi_state = WIFI_UI_LIST;
bool g_wifi_connected = false;
char g_wifi_ssid[33] = "";
char g_wifi_ip[16] = "";
int g_wifi_rssi = 0;
char g_wifi_err[48] = "";
ScanNet g_wifi_scan_list[WIFI_SCAN_MAX] = {
    {"HomeNet-5G", -52, true},
    {"xfinitywifi", -71, false},
    {"HomeNetworkWithVeryLongName5GHz", -66, true},
    {"NETGEAR-Guest", -83, true},
};
int g_scan_count = 4;
bool g_scan_failed = false;
uint32_t g_scan_gen = 1;
WeatherData g_wx = {true, 54.4f, 61, 44, 2, "Staten Island, New York"};
char g_wx_zip[6] = "10301";
bool g_clock_valid = false;
static time_t g_fake_now = 0;
time_t clock_now(void) { return g_fake_now; }
char g_clock_tz[48] = "America/New_York";
void clock_set_source_auto(bool) {}
void clock_apply_manual(int, int) {}
void net_request_scan(void) {}
void net_request_connect(const char *, const char *) {}
void net_set_zip(const char *) {}
const char *wx_condition_text(int code) {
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

bool pin_code_save(const char *code) {
  if (!pin_store_ok) return false;
  std::snprintf(g_pin_code, sizeof(g_pin_code), "%s", code);
  S.pin_enabled = g_pin_code[0] != '\0';
  return true;
}
void panel_request_factory_reset(void) { ++factory_reset_requests; }

/* Host fixtures for the BLE search, assignment and sensor screens. */
uint32_t g_ble_gen = 1;
namespace {
const BleDiscovered demo_sensors[] = {
    {{0x02, 0, 0, 0, 0, 1}, 21.6f, 50, 92, -58, 1000, "ATC_000001"},
    {{0x02, 0, 0, 0, 0, 2}, 19.4f, 48, 87, -71, 1000, "ATC_000002"},
};
struct DemoRoom {
  uint8_t mac[6];
  char name[BLE_ROOM_NAME_SIZE];
};
DemoRoom demo_rooms[BLE_SLOT_COUNT] = {{{0x02, 0, 0, 0, 0, 1}, "Nursery"}};
}  // namespace

void ble_init(void) {}
void ble_loop(uint32_t) {}
void ble_request_scan(void) {}
bool ble_scanning(void) { return false; }
bool ble_scan_failed(void) { return false; }

int ble_search_results(BleDiscovered *out) {
  std::memcpy(out, demo_sensors, sizeof(demo_sensors));
  return sizeof(demo_sensors) / sizeof(demo_sensors[0]);
}

bool ble_slot_has(int slot) {
  return slot >= 0 && slot < BLE_SLOT_COUNT && !ble_mac_is_zero(demo_rooms[slot].mac);
}
const char *ble_room_name(int slot) {
  return ble_slot_has(slot) ? demo_rooms[slot].name : "";
}
int ble_room_slot(const uint8_t mac[6]) {
  for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot)
    if (ble_slot_has(slot) && ble_mac_equal(mac, demo_rooms[slot].mac)) return slot;
  return -1;
}
BleRoomResult ble_assign(const uint8_t mac[6], const char *room) {
  if (!room[0]) return BLE_ROOM_EMPTY;
  if (std::strlen(room) >= BLE_ROOM_NAME_SIZE || ble_mac_is_zero(mac))
    return BLE_ROOM_SAVE_FAILED;
  int slot = ble_room_slot(mac);
  if (slot < 0) {
    slot = 0;
    while (slot < BLE_SLOT_COUNT && ble_slot_has(slot)) ++slot;
    if (slot == BLE_SLOT_COUNT) return BLE_ROOM_FULL;
  }
  std::memcpy(demo_rooms[slot].mac, mac, 6);
  std::strcpy(demo_rooms[slot].name, room);
  ++g_ble_gen;
  return BLE_ROOM_SAVED;
}
bool ble_clear(int slot) {
  if (!ble_slot_has(slot)) return false;
  demo_rooms[slot] = {};
  ++g_ble_gen;
  return true;
}
bool ble_last_display_temp_c(int slot, float *temp_c) {
  if (!temp_c || !ble_slot_has(slot)) return false;
  for (const auto &reading : demo_sensors) {
    if (ble_mac_equal(reading.mac, demo_rooms[slot].mac)) {
      *temp_c = reading.temp_c;
      return true;
    }
  }
  return false;
}
bool ble_slot_temp_c(int slot, float *temp_c, uint32_t) {
  return ble_last_display_temp_c(slot, temp_c);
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

lv_obj_t *visible_label(lv_obj_t *obj, const char *text) {
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_check_type(obj, &lv_label_class) && std::strcmp(lv_label_get_text(obj), text) == 0)
    return obj;
  for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
    if (auto *label = visible_label(lv_obj_get_child(obj, i), text)) return label;
  }
  return nullptr;
}

bool click_label(const char *text) {
  auto *label = visible_label(lv_screen_active(), text);
  if (!label) return false;
  lv_obj_send_event(lv_obj_get_parent(label), LV_EVENT_CLICKED, nullptr);
  nav_pump();
  lv_timer_handler();
  return true;
}

bool enter_pin(const char *digits) {
  for (; *digits; ++digits) {
    const char digit[] = {*digits, '\0'};
    if (!click_label(digit)) return false;
  }
  return true;
}

bool check_pin_menu() {
  lv_screen_load(g_scr[SCR_SETTINGS]);
  refresh_ui(true);
  if (visible_label(lv_screen_active(), "PIN lock") ||
      visible_label(lv_screen_active(), "Change PIN") ||
      !click_label("PIN") || lv_screen_active() != g_scr[SCR_PIN_SETTINGS]) return false;

  auto *off = visible_label(lv_screen_active(), "Off");
  auto *change = visible_label(lv_screen_active(), "Change PIN");
  if (!off || !change || !visible_label(lv_screen_active(), "PIN lock") ||
      !lv_obj_has_state(lv_obj_get_parent(change), LV_STATE_DISABLED)) return false;
  auto *toggle = lv_obj_get_parent(off);
  auto press_lock = [toggle] {
    lv_obj_send_event(toggle, LV_EVENT_RELEASED, nullptr);
    nav_pump();
    lv_timer_handler();
  };
  press_lock();
  if (S.pin_enabled || lv_screen_active() != g_scr[SCR_PIN] ||
      !visible_label(lv_screen_active(), "New PIN") || !click_label("Cancel") ||
      lv_screen_active() != g_scr[SCR_PIN_SETTINGS] || S.pin_enabled || *g_pin_code)
    return false;

  press_lock();
  if (!enter_pin("2468") || !enter_pin("2469") || S.pin_enabled ||
      !visible_label(lv_screen_active(), "PINs do not match") || !enter_pin("2468")) return false;
  pin_store_ok = false;
  const bool save_failed = enter_pin("2468") && !S.pin_enabled &&
                           visible_label(lv_screen_active(), "Could not save PIN. Try again.");
  pin_store_ok = true;
  if (!save_failed || !enter_pin("2468") || lv_screen_active() != g_scr[SCR_PIN_SETTINGS] ||
      !S.pin_enabled || !visible_label(lv_screen_active(), "On") || std::strcmp(g_pin_code, "2468"))
    return false;

  if (!click_label("Change PIN") || lv_screen_active() != g_scr[SCR_PIN] ||
      !visible_label(lv_screen_active(), "Current PIN") || !enter_pin("0000") ||
      !visible_label(lv_screen_active(), "Wrong PIN") || !click_label("Cancel") ||
      lv_screen_active() != g_scr[SCR_PIN_SETTINGS] || std::strcmp(g_pin_code, "2468"))
    return false;
  if (!click_label("Change PIN") || !enter_pin("2468") || !enter_pin("3579") ||
      std::strcmp(g_pin_code, "2468") || !enter_pin("3579") ||
      lv_screen_active() != g_scr[SCR_PIN_SETTINGS] || std::strcmp(g_pin_code, "3579"))
    return false;

  press_lock();
  if (S.pin_enabled || *g_pin_code || lv_screen_active() != g_scr[SCR_PIN_SETTINGS]) return false;
  press_lock();
  return lv_screen_active() == g_scr[SCR_PIN] && !S.pin_enabled &&
         visible_label(lv_screen_active(), "New PIN") && click_label("Cancel");
}

bool check_factory_reset_menu() {
  lv_screen_load(g_scr[SCR_SETTINGS]);
  if (!click_label("Factory reset") || lv_screen_active() != g_scr[SCR_FACTORY_RESET] ||
      !click_label("Cancel") || lv_screen_active() != g_scr[SCR_SETTINGS] ||
      factory_reset_requests != 0) return false;
  if (!click_label("Factory reset") || !click_label("Erase settings") ||
      !click_label("Erase settings") || factory_reset_requests != 1 ||
      !visible_label(lv_screen_active(), "Resetting...")) return false;
  factory_reset_failed();
  return visible_label(lv_screen_active(), "Reset failed. Try again.") &&
         click_label("Cancel") && lv_screen_active() == g_scr[SCR_SETTINGS];
}

bool check_mode_hit_areas() {
  auto *heat = visible_label(g_scr[SCR_MAIN], "Heat");
  if (!heat) return false;
  lv_obj_update_layout(g_scr[SCR_MAIN]);
  auto *pill = lv_obj_get_parent(heat);
  lv_area_t area;
  lv_obj_get_coords(pill, &area);
  const lv_point_t above{(area.x1 + area.x2) / 2, area.y1 - 10};
  const lv_point_t below{above.x, area.y2 + 10};
  if (!lv_obj_hit_test(pill, &above) || !lv_obj_hit_test(pill, &below) || !click_label("Heat"))
    return false;
  auto *cool = visible_label(g_scr[SCR_MAIN], "Cool");
  if (!cool) return false;
  lv_obj_update_layout(g_scr[SCR_MAIN]);
  auto *row = lv_obj_get_parent(cool);
  return lv_obj_get_height(row) == 64 && lv_obj_get_width(row) >= 270 &&
         click_label("Cool") && S.ui_mode == 2 &&
         click_label("Cool") && click_label("Off") && S.ui_mode == 0;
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
  /* Voice screen check (2026-12-09): the frame proves the
   * volume slider is GONE from this screen — the owner
   * consolidated volume into Settings -> Volume the same day
   * the PR #16 slider landed here. The volume.png frame above
   * carries the slider now. */
  if (!render_screen(SCR_VOICE, out_dir + "/voice.png")) return 21;
  /* Profile editor check (2026-12-09): the Heat/Cool pair
   * block's vertical centering is measured on this frame, so
   * the frame set needs the screen. */
  if (!render_screen(SCR_PROFEDIT, out_dir + "/profedit.png")) return 22;
  /* Wi-Fi password keypad (2026-12-09): aimed at the first
   * stub network, so the frame shows the target SSID over the
   * keyboard. The stub scan list is on wifinets.png. */
  wifi_pw_open("HomeNet-5G");
  if (!render_screen(SCR_WIFIPW, out_dir + "/wifipw.png")) return 23;
  /* Weather ZIP keypad (2026-12-09): the numeric keyboard
   * screen behind the Weather screen's ZIP row. */
  if (!render_screen(SCR_ZIP, out_dir + "/zip.png")) return 24;
  /* Header-alignment audit (2026-12-09): the remaining
   * screens with headers, so every screen's title/control
   * ink can be measured — Schedule rides the shared menu
   * header, PIN has its own header (title centered in the
   * zone left of Cancel, the documented exception). */
  if (!render_screen(SCR_SCHEDULE, out_dir + "/schedule.png")) return 25;
  if (!render_screen(SCR_PIN, out_dir + "/pin.png")) return 26;
  if (!render_screen(SCR_PIN_SETTINGS, out_dir + "/pin_settings.png")) return 27;
  /* Show the same signal on both screens for comparison. */
  const ScanNet &connected = g_wifi_scan_list[0];
  g_wifi_state = WIFI_UI_CONNECTED_LIST;
  g_wifi_connected = true;
  std::snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", connected.ssid);
  std::snprintf(g_wifi_ip, sizeof(g_wifi_ip), "192.0.2.10");
  g_wifi_rssi = connected.rssi;
  if (!render_screen(SCR_WIFI, out_dir + "/wifi_connected.png")) return 29;
  if (!render_screen(SCR_WIFINETS, out_dir + "/wifinets.png")) return 28;
  /* Search shows one assigned room and one unassigned device. */
  if (!render_screen(SCR_SENSORS, out_dir + "/sensors.png")) return 44;
  if (!render_screen(SCR_BLESENS, out_dir + "/blesens.png")) return 43;
  /* Verify the home layout with BLE temperatures and no wall sensor. */
  const float saved_wall = g_temp_c;
  const int saved_source = S.ref_source;
  g_temp_c = NAN;
  if (ble_assign(demo_sensors[1].mac, "Bedroom") != BLE_ROOM_SAVED) return 45;
  S.ref_source = 3;
  if (!render_screen(SCR_MAIN, out_dir + "/main_sensor_average.png")) return 46;
  S.ref_source = 1;
  if (!render_screen(SCR_MAIN, out_dir + "/main_sensor_room.png")) return 47;
  if (!ble_clear(1)) return 48;
  g_temp_c = saved_wall;
  S.ref_source = saved_source;
  /* Clock frames (2026-12-11): standby invalid, then a fixed
   * 19:05 wall time in 12-hour (AM/PM group) and 24-hour, and
   * the Time settings screen in Auto and Manual. TZ is pinned
   * to UTC and the epoch composed with mktime so the frames
   * do not depend on the host's zone or clock. */
  setenv("TZ", "UTC0", 1);
  tzset();
  g_clock_valid = false;
  S.time_12h = 1;
  if (!render_screen(SCR_STANDBY, out_dir + "/standby_invalid.png")) return 30;
  {
    struct tm lt {};
    lt.tm_year = 126; lt.tm_mon = 11; lt.tm_mday = 11;
    lt.tm_hour = 19; lt.tm_min = 5; lt.tm_isdst = -1;
    g_fake_now = mktime(&lt);
  }
  g_clock_valid = true;
  if (!render_screen(SCR_STANDBY, out_dir + "/standby_12h.png")) return 31;
  S.time_12h = 0;
  if (!render_screen(SCR_STANDBY, out_dir + "/standby_24h.png")) return 32;
  S.time_12h = 1;
  S.time_auto = 1;
  if (!render_screen(SCR_TIME, out_dir + "/time_auto.png")) return 33;
  /* Manual as it FIRST appears after tapping Manual (build
   * 28): NO scroll — the editor rows sit directly under the
   * source toggle and must be in frame. This is the owner's
   * "manual does nothing" regression frame. */
  S.time_auto = 0;
  if (!render_screen(SCR_TIME, out_dir + "/time_manual.png")) return 34;
  /* 24-hour segment state (build 28 toggle). */
  S.time_auto = 1;
  S.time_12h = 0;
  if (!render_screen(SCR_TIME, out_dir + "/time_auto_24h.png")) return 35;
  S.time_12h = 1;
  /* Celsius frames (build 28 Units): main (big tenths + pair
   * pill), Settings Units segment, Adjust single/dual,
   * standby, weather, profile editor. A real wall reading so
   * the big digits render. */
  S.units_c = 1;
  g_temp_c = 22.2f;
  g_hum = 45.0f;
  S.ui_mode = 3;
  S.heat_sp = 71;
  S.cool_sp = 76;
  if (!render_screen(SCR_MAIN, out_dir + "/main_c.png")) return 36;
  {
    lv_screen_load(g_scr[SCR_SETTINGS]);
    refresh_ui(true);
    uint32_t n = lv_obj_get_child_count(g_scr[SCR_SETTINGS]);
    for (uint32_t i = 0; i < n; i++) {
      lv_obj_t *c = lv_obj_get_child(g_scr[SCR_SETTINGS], i);
      if (lv_obj_is_scrollable(c)) lv_obj_scroll_to_y(c, 260, LV_ANIM_OFF);
    }
  }
  if (!render_screen(SCR_SETTINGS, out_dir + "/settings_c.png")) return 37;
  S.ui_mode = 1;
  if (!render_screen(SCR_ADJUST, out_dir + "/adjust_single_c.png")) return 38;
  S.ui_mode = 3;
  if (!render_screen(SCR_ADJUST, out_dir + "/adjust_dual_c.png")) return 39;
  if (!render_screen(SCR_STANDBY, out_dir + "/standby_c.png")) return 40;
  if (!render_screen(SCR_WEATHER, out_dir + "/weather_c.png")) return 41;
  if (!render_screen(SCR_PROFEDIT, out_dir + "/profedit_c.png")) return 42;
  if (visible_label(g_scr[SCR_SETTINGS], "Doorbell")) {
    std::fprintf(stderr, "Doorbell must be absent from Settings\n");
    return 49;
  }
  if (!check_pin_menu()) {
    std::fprintf(stderr, "PIN menu navigation, toggle or PIN change failed\n");
    return 50;
  }
  S.ui_mode = 0;
  if (!render_screen(SCR_MAIN, out_dir + "/main_off.png") ||
      !visible_label(g_scr[SCR_MAIN], "Off") || visible_label(g_scr[SCR_MAIN], "Manual")) {
    std::fprintf(stderr, "Main screen must show Off without Manual\n");
    return 51;
  }
  S.vac_on = 1;
  refresh_ui(false);
  if (!visible_label(g_scr[SCR_MAIN], "Vacation")) {
    std::fprintf(stderr, "Vacation must remain visible when the mode is Off\n");
    return 53;
  }
  S.vac_on = 0;
  S.ui_mode = 1;
  refresh_ui(false);
  if (!visible_label(g_scr[SCR_MAIN], "Manual")) {
    std::fprintf(stderr, "Manual must return when switching to Heat\n");
    return 52;
  }
  if (!check_mode_hit_areas()) {
    std::fprintf(stderr, "Main screen mode hit areas or picker selection failed\n");
    return 54;
  }
  if (!render_screen(SCR_FACTORY_RESET, out_dir + "/factory_reset.png") || !check_factory_reset_menu()) {
    std::fprintf(stderr, "Factory reset confirmation or cancellation failed\n");
    return 55;
  }
  return 0;
}
