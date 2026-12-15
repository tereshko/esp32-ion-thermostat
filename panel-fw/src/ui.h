/* Panel UI — shared state and screen API.
 * Faithful port of firmware/panel-ui-s3.yaml (ESPHome LVGL build v8)
 * to native LVGL 9 on LovyanGFX. All screens are created ONCE at
 * boot into globals; navigation is lv_screen_load only — handlers
 * never create or delete screens (the ESPHome-test scaffold bug:
 * menu dead + black screen after a few taps). */
#ifndef PANEL_UI_H
#define PANEL_UI_H

#include <lvgl.h>
#include <Arduino.h>

/* ---------------- global state (YAML `globals:`) ---------------- */
struct PanelState {
  int ui_mode;        /* 0 Off 1 Heat 2 Cool 3 Auto */
  int fan_mode;       /* 0 Auto 1 Low 2 Med 3 High */
  int circ_min;
  int heat_sp, cool_sp;                       /* live pair */
  int home_h, home_c, away_h, away_c, sleep_h, sleep_c;
  int day_h, day_c, eve_h, eve_c, night_h, night_c;
  int profiles_on;
  int prof_edit;      /* runtime: 0 Day 1 Evening 2 Night */
  int vac_on, vac_days, vac_h, vac_c;
  int ref_source;     /* 0-1 rooms, 2 wall, 3 average, 4+ more rooms */
  float bright_man;
  int bright_auto;
  float bright_cur;   /* runtime: currently applied backlight 0..1 */
  int night_mode, snd_touch, pin_enabled, vol_pct;
  int time_auto;      /* 1 = Auto (SNTP + ZIP timezone), 0 = Manual */
  int time_12h;       /* 1 = 12-hour clock with AM/PM, 0 = 24-hour */
  int units_c;        /* 0 = Fahrenheit, 1 = Celsius (display only;
                         storage stays F-native, see temp_units.h) */
  float filter_hours;
  int wd_noheat, wd_long, alert_low, alert_hum;
  float sht40_cal_offset;
  int stat_heat_min, stat_cool_min, stat_fan_min, stat_cycles; /* runtime */
  int prev_call; /* runtime: -1 unknown (boot / sensor outage), 0 off, 1 on */
  char pin_buf[5];    /* runtime: digits entered so far */
  char pin_new[5];    /* runtime: candidate code in the change-PIN flow */
  int pin_mode;       /* runtime: 0 unlock, 1 verify current, 2 enter new, 3 repeat new */
  int pin_note;       /* runtime: 0 none, 1 wrong code, 2 codes do not match, 3 save failed */
  int pin_fails;      /* runtime: consecutive failed attempts (RAM only) */
  uint32_t pin_lock_until; /* runtime: millis() input-lockout deadline, 0 = open */
};
extern PanelState S;

/* ---------------- sensors / clock (main.cpp) ---------------- */
extern char g_pin_code[5]; /* empty when PIN lock is off */
bool pin_code_save(const char *code); /* empty code disables the lock */
void panel_request_factory_reset(void);
void factory_reset_failed(void);
extern float g_temp_c;  /* SHT40 temperature, deg C incl. cal offset; NAN = no signal */
extern float g_hum;     /* SHT40 humidity %; NAN = no signal */
extern float g_lux;     /* TSL2591 lux; NAN = sensor absent */
extern bool  g_tsl_ok;
extern uint32_t g_uptime_s;

/* ---------------- screens ---------------- */
enum ScrIdx {
  SCR_MAIN = 0, SCR_STANDBY, SCR_ADJUST, SCR_MENU, SCR_SYSTEM, SCR_FAN,
  SCR_SCHEDULE, SCR_PROFEDIT, SCR_COMFORT, SCR_SENSORS,
  SCR_VACATION, SCR_REMINDERS, SCR_WEATHER, SCR_BRIGHTNESS, SCR_VOLUME,
  SCR_WIFI, SCR_SETTINGS, SCR_ABOUT, SCR_STATS, SCR_PIN,
  SCR_VOICE, SCR_PIN_SETTINGS,
  /* Wi-Fi provisioning (2026-12-09): the password keypad and
   * the weather ZIP keypad. Sub-screens like the PIN screen:
   * back-chevron header, no bottom bar. SCR_WIFINETS
   * (2026-12-10) is the scan list, split off the Wi-Fi status
   * screen. */
  SCR_WIFIPW, SCR_ZIP, SCR_WIFINETS,
  /* Time settings (2026-12-11): source Auto/Manual, 12/24-hour,
   * manual editor, shared ZIP row. Appended last so existing
   * screen indices (and the [hb] log's screen numbers) do not
   * move. */
  SCR_TIME,
  /* Room BLE sensors (2026-12-12): scan list + slot picker.
   * Appended last for the same reason. */
  SCR_BLESENS, SCR_BLEASSIGN, SCR_UPDATE, SCR_FACTORY_RESET, SCR_COUNT
};
extern lv_obj_t *g_scr[SCR_COUNT];
extern lv_obj_t *g_settings_scroll_list, *g_about_scroll_list;

bool build_all_screens(bool show_progress = false);
void ui_set_menu_tap_allowed(bool allowed);
void startup_screen_show(bool new_firmware);
void startup_screen_progress(int percent, const char *stage);
void startup_screen_remove(void);
void update_screen_session(const char *address, const char *password);
void update_screen_progress(int percent, const char *stage, bool draw_now = false);
void go(int idx);                 /* request a screen change (load is deferred) */
void nav_pump(void);              /* loop(): arm a queued screen change for the next handler pass */
void refresh_ui(bool force);      /* port of the YAML refresh_ui script */
int  eff_heat(void);              /* vacation-aware effective pair */
int  eff_cool(void);
/* Open the Wi-Fi password keypad aimed at a network (the Wi-Fi
 * list's row tap does this for secured networks; the host
 * harness uses it to frame the keypad screen). */
void wifi_pw_open(const char *ssid);

/* ---------------- perf instrumentation ----------------
 * [perf] Serial timing (perf pass 2026-12-06): transfer time inside
 * the flush vs the rest of lv_timer_handler (render), plus the
 * wall-clock duration of a full screen-change redraw. Set to 0 to
 * strip every [perf] line and all timing calls. The default lives
 * here behind #ifndef (R6): [env:panel-fw-release] in
 * platformio.ini overrides it with -DPERF_LOG=0; the default env
 * keeps it on while bench logs are still owed. */
#ifndef PERF_LOG
#define PERF_LOG 1
#endif
#if PERF_LOG
void perf_screen_mark(int idx);   /* nav_load_now(): an actual screen load starts here */
void perf_screen_done(void);      /* disp_flush(): last band landed — records only, no print */
void perf_screen_print_pending(void); /* loop(): prints a recorded screen-change time */
#endif

#endif /* PANEL_UI_H */
