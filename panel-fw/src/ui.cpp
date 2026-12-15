/* Panel UI implementation — PORTRAIT 320x480, ecobee new-UI design
 * tokens applied (panel/ECOBEE-DESIGN-TOKENS.md, research
 * 2026-12-04: colors sampled from the owner's ecobee photos with
 * PIL, typeface = Nunito by measured digit-glyph match).
 * Every screen is built once at boot (build_all_screens). Event
 * handlers only mutate PanelState, call refresh_ui(true) and go().
 * No screen is ever created or deleted after boot. */
#include "ui.h"
#include "panel_touch.h"
#include "panel_reference.h"
#include "fonts.h"
#include "theme.h"
#include "net.h"
#include "ble_sensors.h"
#include "clock_fmt.h"
#include "temp_units.h"
#include <time.h>
#include "version.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

PanelState S = {
  1, 0, 15,                 /* ui_mode, fan_mode, circ_min */
  70, 76,                   /* heat_sp, cool_sp */
  72, 76, 62, 82, 68, 78,   /* home, away, sleep */
  70, 74, 71, 75, 68, 76,   /* day, eve, night */
  0, 0,                     /* profiles_on, prof_edit */
  0, 7, 55, 85,             /* vac_on, vac_days, vac_h, vac_c */
  3,                        /* ref_source */
  0.85f, 1, 0.0f,           /* bright_man, bright_auto, bright_cur */
  1, 0, 0, 70,              /* night_mode, snd_touch, pin_enabled, vol_pct */
  1, 1, 0,                  /* time_auto (Auto), time_12h (12-hour), units_c (F) */
  0.0f,                     /* filter_hours */
  15, 45, 55, 60,           /* wd_noheat, wd_long, alert_low, alert_hum */
  0.0f,                     /* sht40_cal_offset */
  0, 0, 0, 0, -1,           /* stat_heat_min, stat_cool_min, stat_fan_min, stat_cycles, prev_call (unknown at boot) */
  "", "", 0, 0, 0, 0        /* pin_buf, pin_new, pin_mode, pin_note, pin_fails, pin_lock_until */
};

lv_obj_t *g_scr[SCR_COUNT] = {0};
static const char *kScrName[SCR_COUNT] = {
  "main", "standby", "adjust", "menu", "system", "fan", "schedule",
  "profedit", "comfort", "sensors", "vacation", "reminders", "weather",
  "brightness", "volume", "wifi", "settings", "about", "stats", "pin",
  "voice", "pin_settings", "wifipw", "zip", "wifinets", "time", "blesens", "bleassign", "update",
  "factory_reset"
};

int eff_heat(void) { return S.vac_on ? S.vac_h : S.heat_sp; }
int eff_cool(void) { return S.vac_on ? S.vac_c : S.cool_sp; }

/* ---- temperature units (display only; storage is F-native) ----
 * Every temperature the panel prints goes through one of these
 * so the Units choice cannot be half-applied. Setpoints use the
 * half-degree C grid; measured values convert exactly. */
static bool units_c(void) { return S.units_c != 0; }
static void fmt_sp(char *b, size_t n, int f) {
  panel_temp::format_setpoint_f(b, n, f, units_c(), true);
}
static void fmt_sp_bare(char *b, size_t n, int f) {
  panel_temp::format_setpoint_f(b, n, f, units_c(), false);
}
static void fmt_pair(char *b, size_t n, int h, int c) {
  char hb[16], cb[16];
  fmt_sp(hb, sizeof(hb), h);
  fmt_sp(cb, sizeof(cb), c);
  snprintf(b, n, "%s / %s", hb, cb);
}
static void fmt_meas_f(char *b, size_t n, double f, int dec) {
  panel_temp::format_measured_f(b, n, f, units_c(), dec, true);
}
static int step_sp(int f, int dir, int lo, int hi) {
  return panel_temp::step_f(f, dir, lo, hi, units_c());
}

/* ================= navigation core + back stack =================
 * Owner defect 2026-12-04: the X on every screen jumped straight
 * HOME, so Main Menu -> Settings -> Sensors -> X landed on the
 * main screen instead of back in Settings. X is now BACK:
 *   go()      forward navigation (menu rows, main-screen entries):
 *             pushes the screen we leave, so X can return to it.
 *   go_tab()  hub bottom-bar switch: the hub pages are roots —
 *             the stack is cleared, tabs never grow it.
 *   go_back() the X button: pops the stack; empty stack = home.
 * Loading the main screen or any hub page is a root jump and
 * clears the stack, so X on a hub page goes home. Explicit home
 * transitions (such as PIN unlock) ride go(MAIN)
 * and inherit the clear.
 *
 * The decision and stack update happen immediately in the event
 * handler, but the actual screen load is deferred: the funnel only
 * queues the target, and nav_pump() — called by loop() after the
 * current lv_timer_handler() pass has returned — arms the async
 * callback. The load therefore runs in the NEXT handler pass,
 * after the current pass has drawn and flushed the pressed state
 * of the button that asked for it. */
static int nav_stack[16];
static int nav_sp = 0;

static bool nav_can(int idx) {
  return idx >= 0 && idx < SCR_COUNT && g_scr[idx] &&
         lv_obj_get_child_count(g_scr[idx]) > 0;
}
static bool nav_is_hub(int idx) {
  return idx == SCR_SYSTEM || idx == SCR_FAN || idx == SCR_VOICE || idx == SCR_MENU;
}
static int nav_current(void) {
  lv_obj_t *a = lv_screen_active();
  for (int i = 0; i < SCR_COUNT; i++) if (g_scr[i] == a) return i;
  return -1;
}
/* Perf: the mark is taken in nav_load_now (the actual-load funnel
 * every screen change passes through — go(), go_tab(), go_back()
 * all end here, via the deferred queue below);
 * perf_screen_done() is called by disp_flush() when the last band
 * of a frame lands and only RECORDS how long the new screen's full
 * redraw took — it runs inside the flush callback with the SPI
 * transaction open, so the Serial print itself is deferred to
 * perf_screen_print_pending(), which loop() calls. */
#if PERF_LOG
static uint32_t g_perf_scr_t0_us = 0;
static int g_perf_scr_idx = -1;
static volatile int g_perf_scr_ready_idx = -1;
static uint32_t g_perf_scr_ready_ms = 0;
void perf_screen_mark(int idx) {
  g_perf_scr_t0_us = micros();
  g_perf_scr_idx = idx;
}
void perf_screen_done(void) {
  if (g_perf_scr_idx < 0) return;
  g_perf_scr_ready_ms = (micros() - g_perf_scr_t0_us) / 1000;
  g_perf_scr_ready_idx = g_perf_scr_idx;
  g_perf_scr_idx = -1;
}
void perf_screen_print_pending(void) {
  if (g_perf_scr_ready_idx < 0) return;
  Serial.printf("[perf] screen -> %s: full redraw %u ms\n",
                kScrName[g_perf_scr_ready_idx],
                (unsigned)g_perf_scr_ready_ms);
  g_perf_scr_ready_idx = -1;
}
#endif

static void nav_load_now(int idx) {
  Serial.printf("[panel-fw][cp] screen -> %s\n", kScrName[idx]);
#if PERF_LOG
  perf_screen_mark(idx);
#endif
  lv_screen_load(g_scr[idx]);
  /* Wi-Fi scan on ENTRY (owner, 2026-12-09; moved to the
   * Networks screen 2026-12-10): the search starts when the
   * user walks INTO the network list — this funnel is the one
   * place every screen change passes through, so entry is
   * exact. The request coalesces with a running scan or waits
   * for an active connect to finish. */
  if (idx == SCR_WIFINETS) net_request_scan();
  /* BLE scan on picker entry, same rule as the Networks
   * screen: the search starts when the user walks in. */
  if (idx == SCR_BLESENS) ble_request_scan();
  /* Owner bug (2026-12-08): scroll position leaked between
   * screens — scroll General down, open Settings, and Settings
   * starts at the bottom. The screens are built once and kept;
   * each list keeps its scroll offset on the list object, and
   * nothing reset it on entry. Every screen entry now starts
   * the screen's scroll container at the top. (Screens are not
   * scrollable themselves — style_screen — so the make_list
   * list is the scrollable child this finds.) */
  {
    uint32_t nchild = lv_obj_get_child_count(g_scr[idx]);
    for (uint32_t i = 0; i < nchild; i++) {
      lv_obj_t *c = lv_obj_get_child(g_scr[idx], i);
      if (lv_obj_is_scrollable(c))
        lv_obj_scroll_to_y(c, 0, LV_ANIM_OFF);
    }
  }
  refresh_ui(true);
}

/* Deferred load: the funnel queues a target; loop() arms it with
 * nav_pump() once the handler pass that took the tap is over, so
 * the lv_async_call callback — and with it the [perf] mark and the
 * load itself — lands in the following handler pass. If several
 * requests land in one pass, the latest target wins (the stack was
 * already updated by each request, in order). */
static int g_pending_nav_idx = -1;
static bool g_pending_nav_scheduled = false;
/* Stack depth a cancel of the pending transition must restore.
 * A navigation request decides the stack change and queues the
 * load as one unit, so the depth is captured BEFORE that request
 * touches the stack: cancelling the load then undoes the whole
 * request, including the entry it pushed (review remark
 * 2026-12-07: the pushed entry survived the cancel, and the next
 * X press popped it onto the same screen — back looked dead).
 * With several requests in one pass the TARGET follows the last
 * request, but the DEPTH stays with the first: a later request
 * captured its "before" depth only after the first one had
 * already pushed, so letting it overwrite the record would
 * strand the first push in the stack (review remark 2026-12-07,
 * follow-up). go_tab() is the one exception: its stack reset is
 * unconditional, so it forces the record to 0 — a cancel must
 * not resurrect the pre-tab stack. -1 = no pending transition. */
static int g_pending_nav_sp = -1;

static void nav_load_async_cb(void *user_data) {
  (void)user_data;
  g_pending_nav_scheduled = false;
  int idx = g_pending_nav_idx;
  g_pending_nav_idx = -1;
  if (idx >= 0) {
    g_pending_nav_sp = -1;   /* consumed: no longer cancellable */
    nav_load_now(idx);
  }
}

static void nav_load(int idx, int restore_sp) {
  g_pending_nav_idx = idx;   /* the latest request retargets the load */
  /* The restore depth belongs to the FIRST queued request: a later
   * request in the same pass captured its depth after the first
   * one had already pushed, so it must not overwrite the record
   * (see the comment on g_pending_nav_sp). */
  if (g_pending_nav_sp < 0) g_pending_nav_sp = restore_sp;
}

/* A navigation request that resolves to the screen already showing
 * cancels any queued transition: the user steered back to where
 * they already are, so the pending load must not fire afterwards.
 * The cancel also rolls the back stack back to the depth recorded
 * when the cancelled transition was queued, undoing that request's
 * stack change along with its load. If the async callback is
 * already armed it reads the cleared target and loads nothing. */
static void nav_cancel_pending(void) {
  if (g_pending_nav_sp >= 0) nav_sp = g_pending_nav_sp;
  g_pending_nav_sp = -1;
  g_pending_nav_idx = -1;
}

void nav_pump(void) {
  if (g_pending_nav_idx < 0 || g_pending_nav_scheduled) return;
  if (lv_async_call(nav_load_async_cb, nullptr) == LV_RESULT_OK) {
    g_pending_nav_scheduled = true;
  } else {
    /* Async allocation failed: never lose a navigation request. */
    int idx = g_pending_nav_idx;
    g_pending_nav_idx = -1;
    g_pending_nav_sp = -1;
    nav_load_now(idx);
  }
}

void go(int idx) {
  if (idx < 0 || idx >= SCR_COUNT || !g_scr[idx]) {
    Serial.printf("[panel-fw][cp] screen -> REFUSED (bad index %d)\n", idx);
    return;
  }
  /* Black-screen guard (owner defect 2026-12-04: "very often a
   * plain black screen when walking the menus"): never load a
   * screen that was not built or built empty — log it and stay
   * on the current screen instead of showing void. */
  if (!nav_can(idx)) {
    Serial.printf("[panel-fw][cp] screen -> REFUSED (%s built empty)\n", kScrName[idx]);
    return;
  }
  int cur = nav_current();
  if (idx == cur) { nav_cancel_pending(); refresh_ui(true); return; }
  int sp_before = nav_sp;   /* depth a cancel of this request restores */
  if (idx == SCR_MAIN || nav_is_hub(idx)) {
    nav_sp = 0;                       /* root jump */
  } else if (cur >= 0 && nav_sp < 16 && (nav_sp == 0 || nav_stack[nav_sp - 1] != cur)) {
    nav_stack[nav_sp++] = cur;        /* remember the opener */
  }
  nav_load(idx, sp_before);
}

static void go_tab(int idx) {
  if (!nav_can(idx)) {
    Serial.printf("[panel-fw][cp] screen -> REFUSED (tab %d)\n", idx);
    return;
  }
  nav_sp = 0;
  if (idx == nav_current()) {
    /* The tab reset stands even when this cancels a pending load:
     * point the restore record at the cleared stack first, so the
     * cancel cannot resurrect the pre-tab entries. */
    g_pending_nav_sp = 0;
    nav_cancel_pending(); refresh_ui(true); return;
  }
  nav_load(idx, 0);
  /* The tab reset above is unconditional, so the restore record
   * follows it even over a depth an earlier request queued in the
   * same pass — nav_load() alone would have kept the older one. */
  g_pending_nav_sp = 0;
}

/* Root transition to a non-hub screen: the same stack reset a
 * hub jump performs (nav_sp = 0, and the pending-restore record
 * forced to 0 so a cancel cannot resurrect the old stack), for
 * exits that must not leave the current screen on the back
 * stack. First user: the PIN unlock screen's Cancel (B1 tail,
 * 2026-12-07) — go(SCR_STANDBY) pushed PIN on every
 * standby -> PIN -> Cancel cycle (+2 stack entries per cycle
 * up to the cap of 16); a successful unlock already leaves via
 * the SCR_MAIN root jump and clears the stack the same way. */
static void go_root(int idx) {
  if (!nav_can(idx)) {
    Serial.printf("[panel-fw][cp] screen -> REFUSED (root %d)\n", idx);
    return;
  }
  nav_sp = 0;
  if (idx == nav_current()) {
    g_pending_nav_sp = 0;
    nav_cancel_pending(); refresh_ui(true); return;
  }
  nav_load(idx, 0);
  g_pending_nav_sp = 0;
}

static void go_back(void) {
  int cur = nav_current();
  int sp_before = nav_sp;   /* depth a cancel of this request restores */
  while (nav_sp > 0) {
    int t = nav_stack[--nav_sp];
    if (nav_can(t)) {
      if (t == cur) { nav_cancel_pending(); refresh_ui(true); return; }
      nav_load(t, sp_before);
      return;
    }
  }
  if (cur != SCR_MAIN && nav_can(SCR_MAIN)) nav_load(SCR_MAIN, sp_before);
  else { nav_cancel_pending(); refresh_ui(true); }
}

/* ================= colors + text roles: include/theme.h =================
 * The palette and the F_* role macros live in theme.h (UI
 * report 03 section 5: one place defines the scale). Values
 * adopted there: primary text #E8EAED, value tone #A9ADB3,
 * cold state #4DA3FF, chrome accent stays #1668DC. */

/* ================= widget helpers ================= */
static lv_obj_t *mk_btn(lv_obj_t *p) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  return b;
}

/* B2 (review 2026-12-08): pressed-state feedback for the
 * transparent "ghost" surfaces. No new palette colors and no
 * transitions: the PRESSED state lays the existing SEL_LIGHT
 * at 20% opacity under the finger, so a tap on a borderless
 * zone is visibly acknowledged. Only the PRESSED selector is
 * set — the resting look is unchanged. Wired into ghost_btn,
 * style_rowbtn (menu/list rows), style_pill (steppers, the
 * mode pill, the System/Fan picker pills), the picker rows
 * and the bottom-bar buttons. */
static void press_feedback(lv_obj_t *b) {
  lv_obj_set_style_bg_color(b, lv_color_hex(SEL_LIGHT), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_STATE_PRESSED);
}

/* ---- refresh write guards (A1, review 2026-12-08) ----
 * refresh_ui() runs every second. In the idle steady state
 * almost none of its writes change anything, but an unguarded
 * lv_label_set_text reallocates the text buffer and
 * invalidates the label's area even for an identical string,
 * and an unguarded style set invalidates too — together they
 * kept the idle screens re-rendering bands on sensor noise
 * alone. Every periodic write in refresh_ui() (and
 * picker_mark(), which it drives) goes through one of these:
 * the write happens only when the value actually differs.
 * The state signature at the top of refresh_ui() is built
 * from the same DISPLAYED (rounded) values — whole degrees F,
 * whole percent, whole lux, age in minutes — so sub-display
 * noise cannot even open the gate. */
static bool set_text_if(lv_obj_t *l, const char *s) {
  if (!l) return false;
  const char *cur = lv_label_get_text(l);
  if (cur && strcmp(cur, s) == 0) return false;
  lv_label_set_text(l, s);
  return true;
}
static void set_text_color_if(lv_obj_t *o, lv_color_t c, lv_part_t part) {
  if (!o) return;
  if (lv_color_eq(lv_obj_get_style_text_color(o, part), c)) return;
  lv_obj_set_style_text_color(o, c, part);
}
static void set_bg_color_if(lv_obj_t *o, lv_color_t c, lv_part_t part) {
  if (!o) return;
  if (lv_color_eq(lv_obj_get_style_bg_color(o, part), c)) return;
  lv_obj_set_style_bg_color(o, c, part);
}
static void set_bg_opa_if(lv_obj_t *o, lv_opa_t v, lv_part_t part) {
  if (!o) return;
  if (lv_obj_get_style_bg_opa(o, part) == v) return;
  lv_obj_set_style_bg_opa(o, v, part);
}
static void set_border_color_if(lv_obj_t *o, lv_color_t c, lv_part_t part) {
  if (!o) return;
  if (lv_color_eq(lv_obj_get_style_border_color(o, part), c)) return;
  lv_obj_set_style_border_color(o, c, part);
}
static void set_border_width_if(lv_obj_t *o, int32_t w, lv_part_t part) {
  if (!o) return;
  if (lv_obj_get_style_border_width(o, part) == w) return;
  lv_obj_set_style_border_width(o, w, part);
}
static void set_hidden_if(lv_obj_t *o, bool hidden) {
  if (!o) return;
  if (lv_obj_is_hidden(o) == hidden) return;
  lv_obj_set_hidden(o, hidden);
}

static lv_obj_t *L(lv_obj_t *p, int x, int y, const lv_font_t *f, lv_color_t col, const char *txt) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, col, 0);
  lv_obj_set_pos(l, x, y);
  return l;
}
static lv_obj_t *Lctr(lv_obj_t *p, const lv_font_t *f, lv_color_t col, const char *txt) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, col, 0);
  lv_obj_center(l);
  return l;
}
static lv_obj_t *Llm(lv_obj_t *p, int x, const lv_font_t *f, lv_color_t col, const char *txt) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, col, 0);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, x, 0);
  return l;
}
static lv_obj_t *Lrm(lv_obj_t *p, int x, const lv_font_t *f, lv_color_t col, const char *txt) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, col, 0);
  lv_obj_align(l, LV_ALIGN_RIGHT_MID, x, 0);
  return l;
}
static lv_obj_t *LctrW(lv_obj_t *p, int x, int y, int w, const lv_font_t *f, lv_color_t col, const char *txt) {
  lv_obj_t *l = L(p, x, y, f, col, txt);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return l;
}
static lv_obj_t *Lwrap(lv_obj_t *p, int x, int y, int w, const char *txt) {
  /* F_NOTE (owner, 2026-12-09): wrapped explanatory text —
   * footnotes and note paragraphs — is the panel's small
   * print and renders at 16 px, one role step under the
   * captions. Every Lfootnote and every centered note rides
   * this helper or Lnote_ctr below, so the class moves as
   * one. */
  lv_obj_t *l = L(p, x, y, F_NOTE, C_MUT, txt);
  lv_obj_set_width(l, w);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  /* Readability pass 2026-12-08 (research lever 5): small
   * text gets +1 px letter spacing, and wrapped notes get
   * ~+20% line spacing (a fifth of the note line height
   * added between lines) — more air inside the strokes at
   * 166 ppi without touching sizes or weights. */
  lv_obj_set_style_text_letter_space(l, 1, 0);
  lv_obj_set_style_text_line_space(l, lv_font_get_line_height(F_NOTE) / 5, 0);
  return l;
}
/* centered variant for the free-standing note paragraphs
 * (Voice, Weather): same F_NOTE role and spacing as Lwrap,
 * centered in its box. */
static lv_obj_t *Lnote_ctr(lv_obj_t *p, int x, int y, int w, const char *txt) {
  lv_obj_t *l = Lwrap(p, x, y, w, txt);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  return l;
}

/* List footnote rule (owner defect 2026-12-07: the Sensors note
 * sat glued to the last row's divider). make_list is a flex
 * column with pad_row 0, so a plain label after the rows lands
 * flush against the last divider. Every footnote under a list
 * goes through this helper: a 14 px gap above it (a top margin —
 * flex ignores set_pos on its children, so the x/y passed to
 * Lwrap do nothing inside a list), the text inset 16 px to
 * align with the row names, and a 288 px block. */
static lv_obj_t *Lfootnote(lv_obj_t *list, const char *txt) {
  lv_obj_t *l = Lwrap(list, 0, 0, 288, txt);
  lv_obj_set_style_margin_top(l, 14, 0);
  lv_obj_set_style_pad_left(l, 16, 0);
  return l;
}

/* ---- name/value row fit (owner, 2026-12-09: the stacked
 * restack supersedes the 2026-12-04/08 one-line regime).
 * History: name and value used to share ONE line in fitted
 * zones (the name capped near 45% of the row, the value
 * right-aligned in the rest), and a value that overflowed its
 * zone ran a circular ticker (owner rule 2026-12-08). The
 * ticker is GONE (owner, 2026-12-09): a scrolling label
 * re-renders forever, and the external review of 2026-12-08
 * traced the bench's visible display glitches to exactly
 * that constant redraw traffic on a marginal SPI wire.
 * The rule now, ecobee's own pattern:
 * - List rows are TWO-LINE STACKED (helpers below): the name
 *   on its own line (F_BODY, x=16, y=7), the value or the
 *   control under it at FULL row width (x=16, w=288). With
 *   the whole width per line, every current string fits on
 *   one line; a longer future value WRAPS to a second line
 *   (LV_LABEL_LONG_MODE_WRAP) instead of scrolling.
 * - Labels that stay single-line by design (menu names and
 *   sub-lines, the System pill values) are CLIPPED, never
 *   scrolled — one_line() below. Their strings are short and
 *   bounded; the fixed one-line height stays load-bearing
 *   (a content-sized height would let LVGL wrap the text and
 *   grow the box over the row's dividers).
 * - The ONE sanctioned clip of a live value: the Wi-Fi
 *   screen's network name (owner, 2026-12-09) — an SSID can
 *   be 32 chars and has no second line to wrap into there.
 * Row geometry (measured on the approved variant-A renders,
 * 2026-12-09): info row 63 px (name y=7, value y=33);
 * stepper row: label y=7, the − / + buttons (40 px, or 34 px
 * on Reminders) at y=35, pulled IN from the screen edges to
 * fixed symmetric positions around the center (owner,
 * 2026-12-09: at the edges the group read as torn apart) —
 * minus at x=65 (x=68 on Reminders), the plus 150 px further
 * right, the value ink-centered at x=160 in the span between
 * them with a ~37 px gap to the widest value's ink on each
 * side; toggle rows are SINGLE-LINE 54 px (owner,
 * 2026-12-09): name left, the 64x44 pill at (240,5). ---- */
static void one_line(lv_obj_t *l, const lv_font_t *f) {
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
  if (f) lv_obj_set_height(l, lv_font_get_line_height(f));
}
/* Single-line names deliberately get NO letter spacing
 * (readability pass 2026-12-08, research lever 5, bench rule
 * from the task): +1 px was tried here and the host-render
 * frames showed it pushing two previously-fitting names over
 * their cap (for example, "Outdoor unit"), because the
 * capped zones have no slack to give. The +1 px spacing
 * therefore applies only where text wraps: captions,
 * footnotes and wrapped notes in Lwrap. */
static void name_cap(lv_obj_t *name, int w) {
  lv_obj_set_width(name, w);
  one_line(name, lv_obj_get_style_text_font(name, LV_PART_MAIN));
}

/* ---- stacked row building blocks (see the fit rule above).
 * The row GEOMETRY is fixed here as constants and each screen
 * builder composes the row primitives (make_row /
 * make_line_row / make_toggle / stepper_btns / step_val)
 * with them inline. The constants, from the approved
 * renders: name line at y=7, control line at y=35, value
 * line of an info row at y=33, text inset x=16, full text
 * width 288. (Toggle rows carry no STACK_ constant: they are
 * single-line 54 px rows, the pre-stack pattern.) */
#define STACK_NAME_Y 7
#define STACK_CTRL_Y 35
#define STACK_VAL_Y 33
#define STACK_INFO_H 63
static lv_obj_t *stack_name(lv_obj_t *row, const char *name) {
  lv_obj_t *l = L(row, 16, STACK_NAME_Y, F_BODY, C_TEXT, name);
  lv_obj_set_width(l, 288);
  one_line(l, F_BODY);
  return l;
}
static lv_obj_t *stack_value(lv_obj_t *row, const char *init) {
  lv_obj_t *l = L(row, 16, STACK_VAL_Y, F_VALUE, C_MUT, init);
  lv_obj_set_width(l, 288);
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
  return l;
}

static void style_screen(lv_obj_t *scr, uint32_t bg) {
  lv_obj_set_style_bg_color(scr, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_set_style_border_width(scr, 0, 0);
  lv_obj_set_scrollable(scr, false);
}
static void style_screen_grad(lv_obj_t *scr) {
  style_screen(scr, BG_TOP);
  /* A2 (review 2026-12-08): BG_TOP == BG_BOT today (flat black),
   * and a gradient descriptor costs a gradient render on every
   * screen draw for zero visual effect. Arm it only if the two
   * stops ever diverge. */
  if (BG_TOP != BG_BOT) {
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
  }
}
static void style_rowbtn(lv_obj_t *o, uint32_t line) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_border_width(o, 1, 0);
  lv_obj_set_style_border_color(o, lv_color_hex(line), 0);
  lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  /* No grey PRESSED fill on list rows (owner, 2026-12-10): it
   * lit at touch-down, before a tap and a scroll can be told
   * apart, so every scroll flashed a row grey. The screen
   * change is the tap's acknowledgement. */
}
static void style_pill(lv_obj_t *o, uint32_t col) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(o, 2, 0);
  lv_obj_set_style_border_color(o, lv_color_hex(col), 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  press_feedback(o);   /* B2 */
}
static void style_plain_obj(lv_obj_t *o) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_scrollable(o, false);
}

/* ---- drawn outline icons (ecobee chrome) ----
 * The owner's ecobee uses THIN OUTLINE icons; the old Material
 * Icons file only ships solid glyphs, so the hamburger, X and
 * the humidity droplet are still drawn with lines/arcs in the
 * proportions measured from the ref photos
 * (panel/ECOBEE-DESIGN-TOKENS.md). The gear, fan, list
 * chevrons and the back arrow used to be drawn too; Build 2
 * (2026-12-07) moved them to the Material Symbols Rounded set
 * (font_msr) — one icon family for the whole panel. */
static lv_obj_t *mk_line(lv_obj_t *p, const lv_point_precise_t *pts, int n, int w, lv_color_t col) {
  lv_obj_t *l = lv_line_create(p);
  lv_line_set_points(l, pts, n);
  lv_obj_set_style_line_width(l, w, 0);
  lv_obj_set_style_line_color(l, col, 0);
  lv_obj_set_style_line_rounded(l, true, 0);
  lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(l, 0, 0);
  lv_obj_set_style_pad_all(l, 0, 0);
  lv_obj_set_clickable(l, false); lv_obj_set_scrollable(l, false);
  return l;
}


/* humidity droplet as a thin closed outline (the font droplet is filled) */
static void make_droplet(lv_obj_t *p, int x, int y, lv_color_t col) {
  static const lv_point_precise_t dp[11] = {
    {7, 1}, {10, 6}, {12, 9}, {13, 12}, {11, 16}, {7, 18},
    {3, 16}, {1, 12}, {2, 9}, {4, 6}, {7, 1}
  };
  lv_obj_t *l = mk_line(p, dp, 11, 2, col);
  lv_obj_set_pos(l, x, y);
}

/* weather icon for the main screen top-left slot (owner photo
 * ecobee-home-live.jpg): a small sun with rays peeking from
 * behind a cloud outline, bottom-right — the ecobee "current
 * conditions" mark. Drawn, in the same thin outline style as
 * the rest of the chrome. Box 36x26 centered on (cx,cy). */
static void make_weather_icon(lv_obj_t *p, int cx, int cy, lv_color_t col) {
  /* sun: ring polyline r=4.5 at (9,7) + 4 short rays */
  static lv_point_precise_t sun[13];
  static lv_point_precise_t rays[4][2];
  static bool init = false;
  if (!init) {
    init = true;
    for (int i = 0; i <= 12; i++) {
      float a = (float)i * 30.0f * (float)M_PI / 180.0f;
      sun[i] = {(lv_value_precise_t)(9.0f + 4.5f * cosf(a)), (lv_value_precise_t)(7.0f + 4.5f * sinf(a))};
    }
    static const float rd[4][4] = {
      {9, 0, 9, 1.2f}, {2.5f, 2, 3.6f, 3.1f}, {15.5f, 2, 14.4f, 3.1f}, {1, 7, 2.3f, 7}
    };
    for (int k = 0; k < 4; k++)
      for (int j = 0; j < 2; j++)
        rays[k][j] = {(lv_value_precise_t)rd[k][j * 2], (lv_value_precise_t)rd[k][j * 2 + 1]};
  }
  lv_obj_t *s = mk_line(p, sun, 13, 2, col);
  lv_obj_set_pos(s, cx - 18, cy - 13);
  for (int k = 0; k < 4; k++) {
    lv_obj_t *r = mk_line(p, rays[k], 2, 2, col);
    lv_obj_set_pos(r, cx - 18, cy - 13);
  }
  /* cloud silhouette in front, lower right */
  static const lv_point_precise_t cloud[11] = {
    {6, 24}, {6, 18}, {9, 13}, {13, 12}, {15, 7}, {20, 5},
    {25, 7}, {27, 11}, {32, 12}, {35, 17}, {35, 24}
  };
  lv_obj_t *c = mk_line(p, cloud, 11, 2, col);
  lv_obj_set_pos(c, cx - 18, cy - 13);
  static const lv_point_precise_t base[2] = {{6, 24}, {35, 24}};
  lv_obj_t *b = mk_line(p, base, 2, 2, col);
  lv_obj_set_pos(b, cx - 18, cy - 13);
}

/* generic navigation callback: user_data = ScrIdx */
static void nav_cb(lv_event_t *e) {
  go((int)(intptr_t)lv_event_get_user_data(e));
}
/* hub bottom-bar callback: a root switch, never a stack push */
static void tab_cb(lv_event_t *e) {
  go_tab((int)(intptr_t)lv_event_get_user_data(e));
}
/* the X button: BACK to the screen that opened this one */
static void x_cb(lv_event_t *e) {
  (void)e;
  go_back();
}

/* ecobee header pattern (owner ref photos): a nav control
 * top-left, screen title ExtraBold and centered, section
 * subtitle under it. Menu-section screens use "Main Menu" as
 * the title and the section name as the subtitle.
 * Owner rule (2026-12-05): ROOT screens (hub pages and other
 * top-level entries) get a close X; SUB screens — anything
 * opened from a menu list — get a back chevron. Both controls
 * are the same button with the same handler (go_back: on hub
 * pages the stack is empty, so it lands home); only the glyph
 * differs. */
/* Header ink alignment (owner defect 2026-12-09: on the bench
 * the X hung visibly BELOW the "Temperature" title). Measured
 * on host-render frames, BEFORE: every title's ink bbox center
 * sat at x=159.0, not 160 (font_title's bearing asymmetry —
 * "Voice" measured 158.5), and both header glyphs sat at ink
 * center y=24.5 while the titles' optical centers are higher.
 * The string-free anchor for a title's optical center is its
 * CAP BAND: font_title's caps are 19 px tall starting 4 px
 * under the label top, so the cap-band center sits at
 * label_y + 13.5 — menu header (label y=8) -> 21.5, title
 * header (label y=10) -> 23.5. (The raw ink bbox is NOT the
 * anchor: the 'p' descender in "Temperature" drags its bbox
 * center to 26.0 while its cap band centers on 23.5, exactly
 * where "Voice" centers too.) The X's ink center lands at
 * glyph_top + 13.5 (button at y=4, ink fills its 20x20 line
 * box), the back chevron's at label_y + 16.5; the glyph tops
 * below put both on their header's cap-band center. Title
 * labels shift +1 px in x, which lands the ink centers on
 * 160.0 / 159.5. The two header builders are the ONLY callers,
 * so the alignment holds structurally for every screen. */
static void make_x_btn(lv_obj_t *scr, int glyph_top) {
  lv_obj_t *x = mk_btn(scr);
  lv_obj_set_size(x, 48, 44);
  lv_obj_set_pos(x, 4, 4);
  lv_obj_set_ext_click_area(x, 10);
  lv_obj_set_style_bg_opa(x, LV_OPA_TRANSP, 0);
  press_feedback(x);   /* B2 */
  lv_obj_set_style_border_width(x, 0, 0);
  lv_obj_set_style_radius(x, 0, 0);
  lv_obj_add_event_cb(x, x_cb, LV_EVENT_CLICKED, nullptr);
  /* bold drawn X — the photo's X is heavy; the font close glyph is thin */
  static const lv_point_precise_t xp1[2] = {{2, 2}, {18, 18}};
  static const lv_point_precise_t xp2[2] = {{18, 2}, {2, 18}};
  lv_obj_t *x1 = mk_line(x, xp1, 2, 4, C_TEXT);
  lv_obj_set_pos(x1, 13, glyph_top);
  lv_obj_t *x2 = mk_line(x, xp2, 2, 4, C_TEXT);
  lv_obj_set_pos(x2, 13, glyph_top);
}
/* back chevron for sub screens: identical button geometry,
 * position and handler as the X — only the glyph changes.
 * Build 2: the arrow_back_ios_new glyph (font_msr) replaces
 * the drawn polyline. Its ink center sits 12.5 px under the
 * label top, so the label y is picked per header type by the
 * same cap-band rule as the X (see the note above). */
static void make_back_btn(lv_obj_t *scr, int glyph_top) {
  lv_obj_t *b = mk_btn(scr);
  lv_obj_set_size(b, 48, 44);
  lv_obj_set_pos(b, 4, 4);
  lv_obj_set_ext_click_area(b, 10);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  press_feedback(b);   /* B2 */
  lv_obj_set_style_border_width(b, 0, 0);
  lv_obj_set_style_radius(b, 0, 0);
  lv_obj_add_event_cb(b, x_cb, LV_EVENT_CLICKED, nullptr);
  L(b, 9, glyph_top, &font_msr, C_TEXT, "\uE2EA");
}
static lv_obj_t *make_menu_header(lv_obj_t *scr, const char *subtitle, bool sub) {
  if (sub) make_back_btn(scr, 5); else make_x_btn(scr, 8);
  LctrW(scr, 1, 8, 320, F_TITLE, C_TEXT, "Main Menu");
  return LctrW(scr, 0, 44, 320, &font_m20, C_TEXT, subtitle);
}
static void make_title_header(lv_obj_t *scr, const char *title) {
  make_x_btn(scr, 10);
  LctrW(scr, 1, 10, 320, F_TITLE, C_TEXT, title);
}

/* ---- hub bottom bar = Main Menu screen switcher ----
 * Owner model (photos ecobee-system-live.jpg / -live2.jpg /
 * ecobee-general-live.jpg / ecobee-fan-live.jpg): the bar is NOT
 * a toolbar, it switches between the four hub pages:
 *   slot 1: circle with the LIVE room temperature = System page
 *   slot 2: mode_fan glyph (font_msr)                = Fan page
 *   slot 3: microphone                               = Voice page
 *   slot 4: settings glyph (font_msr)                = General page
 * The ACTIVE page's slot is FILLED LIGHT with a DARK glyph; the
 * other slots are outline/accent. Slot 1 is the temperature
 * circle on EVERY hub page ("--" with no sensor), never a home
 * icon. Every slot-1 label registers here so refresh_ui can keep
 * all of them current with one write loop.
 * Section contract (owner, 2026-12-07): EVERY screen that
 * renders the bar passes the hub section it belongs to —
 * 0 System, 1 Fan, 2 Voice, 3 General — sub-screens included,
 * so the parent section shows the same filled-disc treatment
 * as on the hub roots. Inactive slots all render in ONE muted
 * tone (C_MUT); no inactive icon sits in the accent blue (the
 * bar's mic and gear did — the mic's on/off state is a header
 * concern only, on the bar it follows the same active/inactive
 * rule as the other slots). */
static lv_obj_t *bar_temp_lbls[24];
static int bar_temp_count = 0;
/* Running-state registries (F3, UI report 2026-12-07): one entry
 * per built bar, in the same order as bar_temp_lbls — slot 0's
 * temperature ring object, slot 1's fan label (Build 2: the
 * mode_fan glyph replaced the drawn blades, so the registry
 * holds the one label and the demand tint is its text color),
 * and the page index the bar was built active for. refresh_ui
 * recolors ring + label and the fan label by actual demand; a
 * bar whose own page is active keeps its filled-disc build
 * colors (the page-active presentation wins on its own page). */
static lv_obj_t *bar_ring_objs[24];
static lv_obj_t *bar_fan_lbls[24];
static int bar_page_active[24];
static int bar_reg_count = 0;

static void make_bottom_bar(lv_obj_t *scr, int active) {
  static const int targets[4] = {SCR_SYSTEM, SCR_FAN, SCR_VOICE, SCR_MENU};
  lv_obj_t *bar = lv_obj_create(scr);
  lv_obj_set_size(bar, 320, 48);
  lv_obj_set_pos(bar, 0, 432);
  lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(bar, 1, 0);
  lv_obj_set_style_border_color(bar, lv_color_hex(DIVIDER), 0);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_radius(bar, 0, 0);
  lv_obj_set_style_pad_all(bar, 0, 0);
  lv_obj_set_scrollable(bar, false);
  int bi = (bar_reg_count < 24) ? bar_reg_count++ : -1;
  if (bi >= 0) bar_page_active[bi] = active;
  for (int i = 0; i < 4; i++) {
    lv_obj_t *b = mk_btn(bar);
    lv_obj_set_size(b, 80, 48);
    lv_obj_set_pos(b, i * 80, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    press_feedback(b);   /* B2 */
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_radius(b, 0, 0);
    bool on = (i == active);
    lv_color_t ic = on ? lv_color_hex(ON_LIGHT) : C_MUT;
    if (on && i > 0) {
      /* active glyph sits on a light filled disc (the photo's
       * filled "72" circle, generalized to every hub page) */
      lv_obj_t *disc = lv_obj_create(b);
      lv_obj_set_size(disc, 32, 32);
      lv_obj_set_pos(disc, 24, 8);
      lv_obj_set_style_bg_color(disc, lv_color_hex(SEL_LIGHT), 0);
      lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
      lv_obj_set_style_border_width(disc, 0, 0);
      lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_pad_all(disc, 0, 0);
      lv_obj_set_scrollable(disc, false);
      lv_obj_set_clickable(disc, false);
    }
    if (i == 0) {
      /* temperature circle: filled light + dark digits when the
       * System page is active, accent outline otherwise */
      lv_obj_t *circ = lv_obj_create(b);
      lv_obj_set_size(circ, 32, 32);
      lv_obj_set_pos(circ, 24, 8);
      lv_obj_set_style_bg_color(circ, lv_color_hex(SEL_LIGHT), 0);
      lv_obj_set_style_bg_opa(circ, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
      lv_obj_set_style_border_width(circ, 2, 0);
      lv_obj_set_style_border_color(circ, on ? lv_color_hex(SEL_LIGHT) : C_MUT, 0);
      lv_obj_set_style_radius(circ, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_pad_all(circ, 0, 0);
      lv_obj_set_scrollable(circ, false);
      lv_obj_set_clickable(circ, false);
      lv_obj_t *tl = Lctr(circ, &font_m20, ic, "--");
      if (bar_temp_count < 24) bar_temp_lbls[bar_temp_count++] = tl;
      if (bi >= 0) bar_ring_objs[bi] = circ;
    } else if (i == 1) {
      /* mode_fan glyph (Build 2): the MSR ink (26x26) centers
       * on the label box, so Lctr puts the ink center exactly
       * on the slot center (40,24) — the same spot the drawn
       * 24x24 fan occupied, inside the active disc. */
      lv_obj_t *fl = Lctr(b, &font_msr, ic, "\uF168");
      if (bi >= 0) bar_fan_lbls[bi] = fl;
    } else if (i == 2) {
      /* mic from the SAME Material Symbols set as the fan and
       * gear (UI report 03 section 3: one set in the bar). The
       * MSR mic ink (18x23, ofs (5,3)) centers on the label box
       * like the fan's does, so Lctr lands it on the slot center
       * exactly as the old font_icon24 label did. */
      Lctr(b, &font_msr, ic, "\uE31D");
    } else {
      /* settings glyph (Build 2) in place of the drawn cog:
       * ink 24x24 centered on the label, so Lctr centers it on
       * the slot exactly like the fan. */
      Lctr(b, &font_msr, ic, "\uE8B8");
    }
    lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)targets[i]);
  }
}

/* Guard list taps and checkable controls when a drag has moved the
 * pointer or changed the scroll position. */
static lv_point_t g_guard_press_pt;
static lv_obj_t *g_guard_scroll_obj;
static int32_t g_guard_scroll_y;
static bool g_guard_dragged;
static bool g_menu_tap_allowed = true;

void ui_set_menu_tap_allowed(bool allowed) { g_menu_tap_allowed = allowed; }

static void row_guard_pressed(lv_event_t *e) {
  lv_indev_t *indev = lv_event_get_indev(e);
  if (indev) lv_indev_get_point(indev, &g_guard_press_pt);
  else g_guard_press_pt = {0, 0};
  g_guard_scroll_obj = nullptr;
  g_guard_scroll_y = 0;
  g_guard_dragged = false;
  lv_obj_t *o = lv_event_get_target_obj(e);
  for (lv_obj_t *p = o ? lv_obj_get_parent(o) : nullptr; p; p = lv_obj_get_parent(p)) {
    if (lv_obj_is_scrollable(p)) {
      g_guard_scroll_obj = p;
      g_guard_scroll_y = lv_obj_get_scroll_y(p);
      break;
    }
  }
}
static bool row_guard_is_drag(lv_event_t *e) {
  if (auto *indev = lv_event_get_indev(e)) {
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    g_guard_dragged |= panel_touch::moved(g_guard_press_pt.x, g_guard_press_pt.y, point.x, point.y);
  }
  g_guard_dragged |= g_guard_scroll_obj &&
                     lv_obj_get_scroll_y(g_guard_scroll_obj) != g_guard_scroll_y;
  return g_guard_dragged;
}

static void row_guard_pressing(lv_event_t *e) {
  row_guard_is_drag(e);
}

static bool row_guard_blocks_action(lv_event_t *e) {
  return row_guard_is_drag(e) || (lv_event_get_indev(e) && !g_menu_tap_allowed);
}

static void row_guard_release(lv_event_t *e) {
  if (!row_guard_blocks_action(e)) return;
  /* Stopping the release also skips the class handler's one
   * legitimate job — clearing the PRESSED state — so do that
   * part here; the checkable flip is what is being blocked. */
  lv_obj_remove_state(lv_event_get_target_obj(e), LV_STATE_PRESSED);
  lv_event_stop_processing(e);
}
static void row_guard_click(lv_event_t *e) {
  if (row_guard_blocks_action(e)) lv_event_stop_processing(e);
}
static void row_guard_attach(lv_obj_t *o) {
  lv_obj_add_event_cb(o, row_guard_pressed, LV_EVENT_PRESSED, NULL);
  lv_obj_add_event_cb(o, row_guard_pressing, LV_EVENT_PRESSING, NULL);
  lv_obj_add_event_cb(o, row_guard_release,
                      (lv_event_code_t)(LV_EVENT_RELEASED | LV_EVENT_PREPROCESS), NULL);
  lv_obj_add_event_cb(o, row_guard_click,
                      (lv_event_code_t)(LV_EVENT_CLICKED | LV_EVENT_PREPROCESS), NULL);
}

/* scrollable flex-column list under the header, above the bar.
 * The list starts right under the header subtitle (title 8..40,
 * subtitle 44..68, so y=78 leaves a normal 10 px step — the old
 * y=128 left a ~60 px dead gap under "General", owner defect
 * 2026-12-04) and runs down to the bottom bar at y=432. */
static lv_obj_t *make_list(lv_obj_t *scr) {
  lv_obj_t *list = lv_obj_create(scr);
  lv_obj_set_size(list, 320, 354);
  lv_obj_set_pos(list, 0, 78);
  style_plain_obj(list);
  lv_obj_set_scrollable(list, true);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  // Intentionally allow the same pull and return at both ends.
  lv_obj_set_scroll_elastic(list, true);
  lv_obj_set_scroll_chain(list, false);
  /* No visible scrollbar on the menu/list pages (UI report
   * 2026-12-07: the Settings list showed a scrollbar although
   * the page is a menu, not a document). Scrolling itself is
   * unchanged — touch drag still moves the list; only the bar
   * is not drawn. */
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_layout(list, LV_LAYOUT_FLEX);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 0, 0);
  /* Footnote clearance (same report: the last footnote line sat
   * on the bottom bar's divider): the list ends flush at the
   * bar (y=432), so give the column 16 px of bottom padding —
   * scrolled to the end, the footnote keeps that gap above the
   * bar instead of touching it. */
  lv_obj_set_style_pad_bottom(list, 16, 0);
  return list;
}

static lv_obj_t *make_row(lv_obj_t *list, int h) {
  lv_obj_t *r = mk_btn(list);
  lv_obj_set_width(r, lv_pct(100));
  lv_obj_set_height(r, h);
  lv_obj_set_flex_grow(r, 0);
  style_rowbtn(r, DIVIDER);
  row_guard_attach(r);   /* a scrolled press never fires this row */
  return r;
}
static lv_obj_t *row_chev(lv_obj_t *row) {
  /* chevron_right glyph (Build 2, font_msr) in place of the
   * drawn polyline. MSR ink is 9x14 at label offset (9,6) with
   * its center on the label center, so RIGHT_MID centers the
   * ink vertically; the -6 x offset accounts for the label's
   * 10 px right bearing (28 adv - 18 ink right edge) and lands
   * the ink's right edge 16 px from the row edge, where the
   * drawn chevron's tip sat. The glyph's ink is smaller than
   * the old 3 px stroke chevron (12x21) — that is the set's
   * own proportion at 28 px. */
  lv_obj_t *l = lv_label_create(row);
  lv_label_set_text(l, "\uE5CC");
  lv_obj_set_style_text_font(l, &font_msr, 0);
  lv_obj_set_style_text_color(l, C_MUT, 0);
  lv_obj_align(l, LV_ALIGN_RIGHT_MID, -6, 0);
  return l;
}
static lv_obj_t *row_chk(lv_obj_t *row, int xoff, bool hidden) {
  lv_obj_t *c = Lrm(row, xoff, &lv_font_montserrat_20, C_CYAN, LV_SYMBOL_OK);
  if (hidden) lv_obj_set_hidden(c, true);
  return c;
}

/* checkable toggle pill (YAML tog_* pattern) */
static lv_obj_t *tog_btn[6];
static lv_obj_t *tog_lbl[6];
enum { TG_PROFILES, TG_VAC, TG_NIGHT, TG_SND, TG_PIN, TG_BAUTO };

static void tog_cb(lv_event_t *e) {
  lv_obj_t *b = lv_event_get_target_obj(e);
  auto *value = static_cast<int *>(lv_event_get_user_data(e));
  *value = lv_obj_has_state(b, LV_STATE_CHECKED);
  refresh_ui(true);
}
static lv_obj_t *make_toggle(lv_obj_t *p, int x, int y, int *value, int slot,
                             const char *init, lv_event_cb_t handler = tog_cb) {
  lv_obj_t *b = mk_btn(p);
  /* 64x44: the report 03 touch-target floor is 44 px; the old
   * 64x32 pill was the smallest target on its screens. Callers
   * center it in their 54 px rows (y=5). */
  lv_obj_set_size(b, 64, 44);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_checkable(b, true);
  lv_obj_set_ext_click_area(b, 8);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(TOG_OFF), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(b, lv_color_hex(TOG_BD), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(C_CYAN_HEX), LV_STATE_CHECKED);
  row_guard_attach(b);   /* the flip rides RELEASED: same drag guard */
  lv_obj_add_event_cb(b, handler, LV_EVENT_VALUE_CHANGED, value);
  tog_btn[slot] = b;
  tog_lbl[slot] = Lctr(b, &font_18, C_TEXT, init);
  return b;
}

/* non-button row object with a bottom line (toggle / stepper rows) */
static lv_obj_t *make_line_row(lv_obj_t *list, int h) {
  lv_obj_t *r = lv_obj_create(list);
  lv_obj_set_width(r, lv_pct(100));
  lv_obj_set_height(r, h);
  lv_obj_set_flex_grow(r, 0);
  style_rowbtn(r, DIVIDER);
  lv_obj_set_scrollable(r, false);
  return r;
}


/* Two-segment left/right choice, the Fan Auto/On pattern at row
 * scale (owner, 2026-12-11: "one normal left-right toggle" for
 * 12/24-hour; the same control now carries Units and the Time
 * source, whose check-rows read as doing nothing on the bench).
 * The halves are plain buttons with their own callbacks and NO
 * row drag guard: a tap on either half always lands. Refresh
 * paints the selected half via seg_paint(). */
struct Seg2 { lv_obj_t *btn[2]; lv_obj_t *lbl[2]; };
static void seg2_build(lv_obj_t *row, int x, int y, int w,
                       const char *a, const char *b,
                       lv_event_cb_t cb, Seg2 *out,
                       const lv_font_t *font = &font_m24) {
  lv_obj_t *seg = lv_obj_create(row);
  lv_obj_set_size(seg, w, 44);
  lv_obj_set_pos(seg, x, y);
  lv_obj_set_style_bg_opa(seg, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(seg, 2, 0);
  lv_obj_set_style_border_color(seg, C_CYAN, 0);
  lv_obj_set_style_radius(seg, 14, 0);
  lv_obj_set_style_pad_all(seg, 0, 0);
  lv_obj_set_scrollable(seg, false);
  const char *names[2] = {a, b};
  int inner = w - 4;
  for (int i = 0; i < 2; i++) {
    lv_obj_t *btn = mk_btn(seg);
    int bw = i == 0 ? inner / 2 : inner - inner / 2;
    lv_obj_set_size(btn, bw, 40);
    lv_obj_set_pos(btn, i == 0 ? 0 : inner / 2, 0);
    lv_obj_set_style_radius(btn, 11, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(SEL_LIGHT), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    out->lbl[i] = Lctr(btn, font, C_TEXT, names[i]);
    lv_obj_set_height(out->lbl[i], lv_font_get_line_height(font));
    lv_label_set_long_mode(out->lbl[i], LV_LABEL_LONG_CLIP);
    out->btn[i] = btn;
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
}
static void seg2_paint(Seg2 *sg, int sel) {
  for (int i = 0; i < 2; i++) {
    set_bg_opa_if(sg->btn[i], i == sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    set_text_color_if(sg->lbl[i], i == sel ? lv_color_hex(ON_LIGHT) : C_TEXT, LV_PART_MAIN);
  }
}

/* ================= modal card picker (owner photo
 * ecobee-mode-picker.jpg, 2026-12-04) =================
 * Tapping a pill opens a CENTERED MODAL CARD over the dimmed
 * screen: a large rounded frame (~76% of the width), options as
 * full-width rows with hairline dividers, the SELECTED option
 * filled LIGHT with DARK text. Tap outside the card closes it
 * with no change. This replaces the old dropdown panels (the
 * Comfort one even opened UP over the header). One Picker per
 * call site, built once at boot, hidden until used. */
struct Picker {
  lv_obj_t *ov;        /* full-screen overlay (scrim + card) */
  lv_obj_t *rows[8];
  lv_obj_t *lbls[8];
  int n;
};
static void picker_scrim_cb(lv_event_t *e) {
  lv_obj_set_hidden((lv_obj_t *)lv_event_get_user_data(e), true);
}
static void picker_build(lv_obj_t *scr, Picker *pk, int n, int row_h,
                         const char **names, const int *vals, lv_event_cb_t cb, int cw = 244) {
  pk->n = n;
  lv_obj_t *ov = lv_obj_create(scr);
  pk->ov = ov;
  lv_obj_set_size(ov, 320, 480);
  lv_obj_set_pos(ov, 0, 0);
  lv_obj_set_style_bg_opa(ov, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(ov, 0, 0);
  lv_obj_set_style_radius(ov, 0, 0);
  lv_obj_set_style_pad_all(ov, 0, 0);
  lv_obj_set_scrollable(ov, false);
  lv_obj_set_hidden(ov, true);
  lv_obj_t *scrim = lv_obj_create(ov);
  lv_obj_set_size(scrim, 320, 480);
  lv_obj_set_pos(scrim, 0, 0);
  lv_obj_set_style_bg_color(scrim, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(scrim, LV_OPA_70, 0);
  lv_obj_set_style_border_width(scrim, 0, 0);
  lv_obj_set_style_radius(scrim, 0, 0);
  lv_obj_set_style_pad_all(scrim, 0, 0);
  lv_obj_set_scrollable(scrim, false);
  lv_obj_set_clickable(scrim, true);
  lv_obj_add_event_cb(scrim, picker_scrim_cb, LV_EVENT_CLICKED, ov);
  /* Card border hygiene (owner defect 2026-12-04: the selected
   * row's light fill spilled past the card's rounded corners and
   * stray pixels lined the top/side edges). Three causes, three
   * fixes: (1) children are NOT clipped to a parent's radius by
   * default — clip_corner makes the row fills stop at the arc;
   * (2) the rows were sized to the card's OUTER width (244) while
   * the flex content box is 242 (1 px border each side), so every
   * row stuck out 1 px past the frame on both sides — rows now
   * take the content width (pct 100); (3) the card height ignored
   * its own border, so the last row overflowed 2 px at the
   * bottom — the height now includes the 2 border pixels. */
  const int ch = n * row_h + 2;
  lv_obj_t *card = lv_obj_create(ov);
  lv_obj_set_size(card, cw, ch);
  lv_obj_set_pos(card, (320 - cw) / 2, (480 - ch) / 2);
  lv_obj_set_style_bg_color(card, lv_color_hex(PANEL_BG), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_border_color(card, lv_color_hex(CARD_BD), 0);
  lv_obj_set_style_radius(card, 20, 0);
  lv_obj_set_style_clip_corner(card, true, 0);
  lv_obj_set_style_pad_all(card, 0, 0);
  lv_obj_set_scrollable(card, false);
  lv_obj_set_layout(card, LV_LAYOUT_FLEX);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(card, 0, 0);
  for (int i = 0; i < n; i++) {
    lv_obj_t *row = mk_btn(card);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, row_h);
    lv_obj_set_flex_grow(row, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    press_feedback(row);   /* B2 */
    lv_obj_set_style_radius(row, 0, 0);
    lv_obj_set_style_border_width(row, (i == n - 1) ? 0 : 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(DIVIDER), 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    pk->lbls[i] = Lctr(row, &font_24, C_TEXT, names[i]);
    pk->rows[i] = row;
    row_guard_attach(row);   /* travel guard: a dragged press picks nothing */
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, (void *)(intptr_t)vals[i]);
  }
}
static void picker_toggle(Picker *pk) {
  if (lv_obj_is_hidden(pk->ov)) {
    lv_obj_set_hidden(pk->ov, false);
    lv_obj_move_foreground(pk->ov);
  } else {
    lv_obj_set_hidden(pk->ov, true);
  }
}
static void picker_hide(Picker *pk) { lv_obj_set_hidden(pk->ov, true); }
/* selected row = light fill + dark text (the photo's "Off").
 * Guarded writes (A1): picker_mark runs inside every refresh
 * of its host screens, and an unguarded pass re-invalidated
 * every row of every picker on each run. */
static void picker_mark(Picker *pk, const int *vals, int cur) {
  for (int i = 0; i < pk->n; i++) {
    bool sel = (vals[i] == cur);
    set_bg_color_if(pk->rows[i], lv_color_hex(SEL_LIGHT), LV_PART_MAIN);
    set_bg_opa_if(pk->rows[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    set_text_color_if(pk->lbls[i], sel ? lv_color_hex(ON_LIGHT) : C_TEXT, LV_PART_MAIN);
  }
}

/* ================= stepper actions (YAML on_click lambdas) ================= */
enum StepAct {
  A_ADJ_M, A_ADJ_P, A_ADJH_M, A_ADJH_P, A_ADJC_M, A_ADJC_P,
  A_PEH_M, A_PEH_P, A_PEC_M, A_PEC_P,
  A_VD_M, A_VD_P, A_VH_M, A_VH_P, A_VC_M, A_VC_P,
  A_WN_M, A_WN_P, A_WL_M, A_WL_P, A_AL_M, A_AL_P, A_AH_M, A_AH_P,
  A_BR_M, A_BR_P,
  A_TMH_M, A_TMH_P, A_TMM_M, A_TMM_P
};
/* The >= 3 F heat/cool gap binds ONLY in Auto (owner rule,
 * 2026-12-07). The single-mode steppers below edit their setpoint
 * over its full own range (heat 50..85, cool 50..99) with no
 * cross-clamp and no pushing of the other setpoint, so a pair
 * saved from Heat/Cool/Off may violate the gap. Entering Auto
 * reconciles the pair once, deterministically: raise cool to
 * heat + 3; if that would exceed cool's max (99), lower heat to
 * cool - 3 instead. The dual (Auto) steppers further down keep
 * the gap by pushing the other setpoint, as before. */
static void pair_gap_fix(int &h, int &c) {
  if (c >= h + 3) return;
  if (h + 3 <= 99) c = h + 3;
  else h = c - 3;
}
static void reconcile_auto_pairs(void) {
  pair_gap_fix(S.heat_sp, S.cool_sp);
  pair_gap_fix(S.vac_h, S.vac_c);
}

/* Touch-N-Go, reworked (owner rules, 2026-12-09): an edit
 * here just moves the live pair — no stored flag flips with
 * it. The DISPLAYED profile is derived from the pair and the
 * mode (derived_profile() above refresh_ui()): an edit that
 * breaks the match with the active profile's stored pair
 * shows Manual, and an edit that lands exactly on a stored
 * pair shows that profile again. The 2026-12-07 rule ("an
 * edit drops the stored selection to Manual") is gone: it
 * made the stored selection and the displayed one fight —
 * the bench case was Home picked, heat set to 75 by hand,
 * and Comfort still showing Home because the flag had been
 * written by a path the edit did not take. The vacation
 * branches of the adjust actions and the profile editor
 * edit their own pairs and are outside the derivation, as
 * before. */

/* Manual clock editor step: read the live wall time, step one
 * field (wrapping, no carry), apply at once. An invalid clock
 * starts from 12:00 — the same base switching to Manual uses. */
static void manual_clock_step(bool hour, int delta) {
  int h = 12, m = 0;
  if (g_clock_valid) {
    time_t t = clock_now();
    struct tm lt;
    if (localtime_r(&t, &lt)) { h = lt.tm_hour; m = lt.tm_min; }
  }
  if (hour) h = panel_clock::step_hour24(h, delta);
  else m = panel_clock::step_minute(m, delta);
  clock_apply_manual(h, m);
}

static void step_cb(lv_event_t *e) {
  int a = (int)(intptr_t)lv_event_get_user_data(e);
  switch (a) {
    /* adjust, single (mode-dependent; vacation pair when vac_on).
     * Single modes only: NO pair gap here — see pair_gap_fix.
     * Temperature steps go through step_sp(): +/-1 F, or the
     * half-degree C grid in Celsius (temp_units.h). */
    case A_ADJ_M:
      if (S.vac_on) {
        if (S.ui_mode == 2) S.vac_c = step_sp(S.vac_c, -1, 50, 99);
        else S.vac_h = step_sp(S.vac_h, -1, 50, 85);
      } else {
        if (S.ui_mode == 2) S.cool_sp = step_sp(S.cool_sp, -1, 50, 99);
        else S.heat_sp = step_sp(S.heat_sp, -1, 50, 85);
      } break;
    case A_ADJ_P:
      if (S.vac_on) {
        if (S.ui_mode == 2) S.vac_c = step_sp(S.vac_c, 1, 50, 99);
        else S.vac_h = step_sp(S.vac_h, 1, 50, 85);
      } else {
        if (S.ui_mode == 2) S.cool_sp = step_sp(S.cool_sp, 1, 50, 99);
        else S.heat_sp = step_sp(S.heat_sp, 1, 50, 85);
      } break;
    /* adjust, dual heat. A step that would cross the 3 F gap
     * does not move (in Celsius a half-degree step can jump
     * 2 F, so the candidate is checked, not the current). */
    case A_ADJH_M:
      if (S.vac_on) { S.vac_h = step_sp(S.vac_h, -1, 50, 85); if (S.vac_c < S.vac_h + 3) S.vac_c = S.vac_h + 3; }
      else { S.heat_sp = step_sp(S.heat_sp, -1, 50, 85); if (S.cool_sp < S.heat_sp + 3) S.cool_sp = S.heat_sp + 3; }
      break;
    case A_ADJH_P: {
      int *h = S.vac_on ? &S.vac_h : &S.heat_sp;
      int c = S.vac_on ? S.vac_c : S.cool_sp;
      int n = step_sp(*h, 1, 50, 85);
      if (n <= c - 3) *h = n;
    } break;
    /* adjust, dual cool */
    case A_ADJC_M: {
      int *c = S.vac_on ? &S.vac_c : &S.cool_sp;
      int h = S.vac_on ? S.vac_h : S.heat_sp;
      int n = step_sp(*c, -1, 50, 99);
      if (n >= h + 3) *c = n;
    } break;
    case A_ADJC_P:
      if (S.vac_on) S.vac_c = step_sp(S.vac_c, 1, 50, 99);
      else S.cool_sp = step_sp(S.cool_sp, 1, 50, 99);
      break;
    /* profile editor */
    case A_PEH_M: {
      int *h = (S.prof_edit == 0) ? &S.day_h : (S.prof_edit == 1) ? &S.eve_h : &S.night_h;
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      *h = step_sp(*h, -1, 50, 85);
      /* independent invariant, NOT guarded by the step above: cool must
       * always stay at least heat + 3, even when heat did not move */
      if (*c < *h + 3) *c = *h + 3;
    } break;
    case A_PEH_P: {
      int *h = (S.prof_edit == 0) ? &S.day_h : (S.prof_edit == 1) ? &S.eve_h : &S.night_h;
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      int n = step_sp(*h, 1, 50, 85);
      if (n <= *c - 3) *h = n;
    } break;
    case A_PEC_M: {
      int *h = (S.prof_edit == 0) ? &S.day_h : (S.prof_edit == 1) ? &S.eve_h : &S.night_h;
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      int n = step_sp(*c, -1, 50, 99);
      if (n >= *h + 3) *c = n;
    } break;
    case A_PEC_P: {
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      *c = step_sp(*c, 1, 50, 99);
    } break;
    /* vacation page steppers */
    case A_VD_M: if (S.vac_days > 1) S.vac_days -= 1; break;
    case A_VD_P: if (S.vac_days < 30) S.vac_days += 1; break;
    case A_VH_M: S.vac_h = step_sp(S.vac_h, -1, 50, 85); if (S.vac_c < S.vac_h + 3) S.vac_c = S.vac_h + 3; break;
    case A_VH_P: { int n = step_sp(S.vac_h, 1, 50, 85); if (n <= S.vac_c - 3) S.vac_h = n; } break;
    case A_VC_M: { int n = step_sp(S.vac_c, -1, 50, 99); if (n >= S.vac_h + 3) S.vac_c = n; } break;
    case A_VC_P: S.vac_c = step_sp(S.vac_c, 1, 50, 99); break;
    /* reminders steppers */
    case A_WN_M: if (S.wd_noheat > 5) S.wd_noheat -= 5; break;
    case A_WN_P: if (S.wd_noheat < 60) S.wd_noheat += 5; break;
    case A_WL_M: if (S.wd_long > 15) S.wd_long -= 5; break;
    case A_WL_P: if (S.wd_long < 120) S.wd_long += 5; break;
    case A_AL_M: S.alert_low = step_sp(S.alert_low, -1, 40, 65); break;
    case A_AL_P: S.alert_low = step_sp(S.alert_low, 1, 40, 65); break;
    case A_AH_M: if (S.alert_hum > 40) S.alert_hum -= 5; break;
    case A_AH_P: if (S.alert_hum < 80) S.alert_hum += 5; break;
    /* brightness steppers (the sliders are gone, owner
     * 2026-12-07: no sliders anywhere — the ONE exception is
     * the master Volume slider, 2026-12-09, which writes
     * S.vol_pct directly from its own callback; it has no
     * stepper actions). Step 5, the range the slider had
     * (brightness 15..100). The step is computed in integer
     * percent, so repeated steps cannot drift the float.
     * A brightness tap that changes the level sets bright_auto
     * = 0, exactly what the slider's change callback did; a tap
     * at the rail changes nothing and leaves auto alone, also
     * like the slider (no change, no callback). */
    case A_BR_M: {
      int pct = (int)(S.bright_man * 100.0f + 0.5f);
      if (pct > 15) { pct = (pct - 5 < 15) ? 15 : pct - 5; S.bright_man = pct / 100.0f; S.bright_auto = 0; }
    } break;
    case A_BR_P: {
      int pct = (int)(S.bright_man * 100.0f + 0.5f);
      if (pct < 100) { pct = (pct + 5 > 100) ? 100 : pct + 5; S.bright_man = pct / 100.0f; S.bright_auto = 0; }
    } break;
    /* manual clock editor */
    case A_TMH_M: manual_clock_step(true, -1); break;
    case A_TMH_P: manual_clock_step(true, 1); break;
    case A_TMM_M: manual_clock_step(false, -1); break;
    case A_TMM_P: manual_clock_step(false, 1); break;
  }
  refresh_ui(true);
}

/* stepper pill button pair; border color is a parameter so the
 * adjust screen can carry the mode accent (heat orange / cold
 * blue). The plain stepper_btns default ring is the cold blue
 * C_COOL_HEX (UI report 03 section 4: blue means cold, one
 * color = one meaning; the darker chrome accent no longer
 * colors stepper rings). */
static void stepper_btns_col(lv_obj_t *p, int bx, int by, int bs, const lv_font_t *f,
                             int minus_act, int plus_act, int gap, uint32_t col,
                             lv_obj_t **out_m, lv_obj_t **out_p) {
  lv_obj_t *m = mk_btn(p);
  lv_obj_set_size(m, bs, bs); lv_obj_set_pos(m, bx, by);
  style_pill(m, col);
  Lctr(m, f, C_TEXT, "−");
  lv_obj_add_event_cb(m, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)minus_act);
  lv_obj_t *pl = mk_btn(p);
  lv_obj_set_size(pl, bs, bs); lv_obj_set_pos(pl, bx + gap, by);
  style_pill(pl, col);
  Lctr(pl, f, C_TEXT, "+");
  lv_obj_add_event_cb(pl, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)plus_act);
  if (out_m) *out_m = m;
  if (out_p) *out_p = pl;
}
static void stepper_btns(lv_obj_t *p, int bx, int by, int bs, const lv_font_t *f,
                         int minus_act, int plus_act, int gap) {
  stepper_btns_col(p, bx, by, bs, f, minus_act, plus_act, gap, C_COOL_HEX, nullptr, nullptr);
}

/* stepper value label: ONE line, never wraps (owner defect
 * 2026-12-04: on Reminders the humidity value showed "60" with
 * the "%" wrapped onto a second line below — the label was
 * 42 px wide and LVGL's default long mode is WRAP). Callers pass
 * the full free zone between the − and + buttons (the stacked
 * stepper rows: 110 px with 40 px buttons, 116 px with 34 px
 * buttons, centered on the screen axis), and the long mode is
 * CLIP: a value can neither wrap nor paint outside its zone. */
static lv_obj_t *step_val(lv_obj_t *p, int x, int y, int w, const lv_font_t *f, const char *init) {
  lv_obj_t *l = LctrW(p, x, y, w, f, C_TEXT, init);
  lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
  return l;
}

/* ================= dynamic widget handles (refresh targets) ================= */
static lv_obj_t *lbl_mode_pill, *lbl_hum, *lbl_big, *lbl_main_room, *lbl_main_prof;
static lv_obj_t *mode_pill_btn, *mode_pill_half_l, *mode_pill_half_r;
static Picker pk_main_mode, pk_sys_mode, pk_sys_com, pk_fan_circ;
static lv_obj_t *sp_pill, *sp_icon, *sp_val;
static lv_obj_t *sys_mode_val, *sys_com_val, *sys_status;
static lv_obj_t *fan_seg_btn[2], *fan_seg_lbl[2], *fan_note, *fan_circ_val;
static lv_obj_t *sb_mode, *sb_big, *sb_time, *sb_ampm, *sb_date;
static lv_obj_t *adj_single, *adj_dual, *adj_val, *adj_h_val, *adj_c_val, *adj_note;
static lv_obj_t *adj_m_btn, *adj_p_btn;
static lv_obj_t *sch_night, *sch_day, *sch_eve, *sch_d[7];
static lv_obj_t *pe_title, *pe_h_val, *pe_c_val;
static lv_obj_t *com_t_home, *com_t_away, *com_t_sleep, *com_active, *com_cards[3], *com_chks[3];
static lv_obj_t *vol_slider;
static lv_obj_t *sen_names[BLE_SLOT_COUNT];
static lv_obj_t *sen_vals[BLE_SLOT_COUNT + 2], *sen_chks[BLE_SLOT_COUNT + 2];
static lv_obj_t *sen_rows[BLE_SLOT_COUNT + 2];

using panel_reference::room_source;
static lv_obj_t *lbl_vac_days, *lbl_vac_h, *lbl_vac_c;
static lv_obj_t *lbl_filter_val, *bar_filter, *lbl_wd_noheat, *lbl_wd_long, *lbl_alert_low, *lbl_alert_hum;
static lv_obj_t *lbl_lux_val, *set_val_bright, *set_val_vol, *lbl_bright_val, *set_val_time;
static lv_obj_t *tm_cur_val, *tm_zip_val, *tm_hour_val, *tm_min_val, *tm_ampm_val;
static Seg2 tm_src_seg, tm_fmt_seg, units_seg;
static lv_obj_t *tm_edit_rows[3];
static lv_obj_t *lux_row = nullptr;
static lv_obj_t *menu_val_comfort, *menu_val_system;
static lv_obj_t *lbl_wifi_status, *lbl_wifi_ssid, *lbl_wifi_sig, *lbl_wifi_ip, *menu_val_wifi;
static lv_obj_t *wifi_act_val, *wifi_err_lbl, *wifi_scan_val;
static lv_obj_t *wifi_rows[WIFI_SCAN_MAX], *wifi_row_ssid[WIFI_SCAN_MAX];
static lv_obj_t *wifi_row_bar[WIFI_SCAN_MAX][4];   /* signal glyph, 4 bars */
static lv_obj_t *wifi_sig_bar[4];                  /* same glyph, status screen */
/* W4 (review 2026-12-10): the UI's own copy of the networks the
 * rows currently SHOW. A row tap reads this copy, never
 * g_wifi_scan_list by index — a scan landing between the paint
 * and the tap would otherwise connect to whatever network now
 * sits at that index. */
static ScanNet wifi_shown[WIFI_SCAN_MAX];
static int wifi_shown_count = 0;
static lv_obj_t *lbl_main_wx;
static lv_obj_t *wx_temp, *wx_cond, *wx_place, *wx_hilo, *wx_zip_val, *wx_note;
static lv_obj_t *pw_ssid_lbl, *pw_ta, *zip_ta, *pw_kb, *zip_kb;
static lv_obj_t *about_ver, *about_ip, *about_up;
static lv_obj_t *st_heat, *st_cool, *st_fan, *st_cyc;
static lv_obj_t *pin_dots_c[4], *pin_msg, *pin_title;

/* animated setpoint numbers: declarations (impl. near refresh_ui) */
struct NumAnim { int *disp; lv_obj_t *label; };
static int adj_d_val = -999, adj_d_h = -999, adj_d_c = -999;
static NumAnim na_val{&adj_d_val, nullptr}, na_h{&adj_d_h, nullptr}, na_c{&adj_d_c, nullptr};


/* ================= MAIN (ecobee new UI, portrait) =================
 * Owner ref photo ecobee-home-live.jpg is the FRAME: black
 * background; the top-row elements share the y=31 axis and
 * have equal gaps between their visible edges: WEATHER icon (sun behind a
 * cloud, drawn; opens the Weather screen — the 2026-12-04 night
 * photo misread this mark as a gear and a whole Quick Changes
 * branch grew from that; the hub's System page covers quick
 * changes, no separate entry is invented), mode pill (opens the
 * modal mode picker), microphone (opens the Voice screen;
 * crossed out while the mic is not connected), hamburger (opens
 * the Main Menu hub at its System page). Humidity in accent
 * blue with a droplet under the top row; the current
 * temperature HUGE and light (Nunito Light 128, bare number, no
 * degree sign) in the center. When the system is heating or
 * cooling, a setpoint pill in the mode accent sits under the
 * digits (official ecobee renders show the same pill). Tap on
 * the number opens the adjust screen. */
static void mode_pill_cb(lv_event_t *e) {
  (void)e;
  picker_toggle(&pk_main_mode);
}
static void dd_row_cb(lv_event_t *e) {
  S.ui_mode = (int)(intptr_t)lv_event_get_user_data(e);
  if (S.ui_mode == 3) reconcile_auto_pairs();  /* Auto entry: one-shot gap fix */
  picker_hide(&pk_main_mode);
  refresh_ui(true);
}
static lv_obj_t *ghost_btn(lv_obj_t *p, int x, int y, int w, int h) {
  lv_obj_t *b = mk_btn(p);
  lv_obj_set_size(b, w, h);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  press_feedback(b);   /* was explicitly TRANSP when pressed: no feedback at all */
  lv_obj_set_style_border_width(b, 0, 0);
  lv_obj_set_style_radius(b, 8, 0);
  return b;
}

/* Microphone state — the single flag the main-screen header
 * icon and the Voice screen both read. The SPH0645 is not
 * wired in this build, so it starts false (header mic muted
 * and crossed out, Voice screen on its stub text); the voice
 * stage flips it when the mic comes online and both follow. */
static bool g_mic_connected = false;

static void build_main(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_MAIN] = scr;
  style_screen_grad(scr);

  // Space the visible elements, including the wider mode pill.
  constexpr int weather_center_x = 40;
  constexpr int menu_center_x = 280;
  constexpr int weather_right = weather_center_x + 18;
  constexpr int menu_left = menu_center_x - 11;
  constexpr int mode_width = 74;
  const int mic_width = g_mic_connected ? 18 : 23;
  const int free_width = menu_left - weather_right - mode_width - mic_width;
  const int mode_x = weather_right + free_width / 3;
  const int mic_left = weather_right + mode_width + (2 * free_width) / 3;

  constexpr int axis_y = 31;
  constexpr int tap_width = 64;
  constexpr int tap_height = 46;
  constexpr int tap_y = axis_y - tap_height / 2;
  constexpr int menu_button_x = menu_center_x - tap_width / 2;

  lv_obj_t *wx = ghost_btn(scr, weather_center_x - tap_width / 2, tap_y,
                           tap_width, tap_height);
  make_weather_icon(wx, tap_width / 2, tap_height / 2, C_TEXT);
  lv_obj_add_event_cb(wx, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_WEATHER);
  lbl_main_wx = LctrW(scr, weather_center_x - 40, 58, 80, &font_m20, C_TEXT, "--");

  // Keep the pill the same size for every mode.
  constexpr int mode_height = 28;
  lv_obj_t *mode_btn = mode_pill_btn = mk_btn(scr);
  lv_obj_set_size(mode_btn, mode_width, mode_height);
  lv_obj_set_pos(mode_btn, mode_x, axis_y - mode_height / 2);
  lv_obj_set_ext_click_area(mode_btn, 12);
  style_pill(mode_btn, 0xFFFFFF);
  lv_obj_set_style_border_width(mode_btn, 2, 0);
  lbl_mode_pill = Lctr(mode_btn, &font_m20, C_TEXT, "Heat");
  lv_obj_add_event_cb(mode_btn, mode_pill_cb, LV_EVENT_CLICKED, nullptr);

  /* Auto's two-tone outline (owner spec 2026-12-07): two
   * polyline halves tracing the pill's stadium outline —
   * left half accent blue, right half heat orange, split at
   * the top/bottom midpoints (x=37). They follow the path
   * the native 2 px border takes (stroke centerline radius
   * 13 around the end centers (14,14) and (60,14)), so the
   * outline stays continuous with the single-color modes;
   * refresh shows them only in Auto and drops the native
   * border to width 0 meanwhile. Points are generated once
   * into static buffers (lv_line keeps the pointer). */
  {
    static lv_point_precise_t pts_l[15], pts_r[15];
    static bool init = false;
    if (!init) {
      init = true;
      int n = 0;
      pts_l[n++] = {37, 1};
      for (int a = 270; a >= 90; a -= 15) {
        float r = (float)a * (float)M_PI / 180.0f;
        pts_l[n++] = {(lv_value_precise_t)(14.0f + 13.0f * cosf(r)),
                      (lv_value_precise_t)(14.0f + 13.0f * sinf(r))};
      }
      pts_l[n++] = {37, 27};
      n = 0;
      pts_r[n++] = {37, 1};
      for (int a = 270; a <= 450; a += 15) {
        float r = (float)a * (float)M_PI / 180.0f;
        pts_r[n++] = {(lv_value_precise_t)(60.0f + 13.0f * cosf(r)),
                      (lv_value_precise_t)(14.0f + 13.0f * sinf(r))};
      }
      pts_r[n++] = {37, 27};
    }
    mode_pill_half_l = mk_line(mode_btn, pts_l, 15, 2, C_COOL);
    mode_pill_half_r = mk_line(mode_btn, pts_r, 15, 2, C_HEAT);
    lv_obj_set_hidden(mode_pill_half_l, true);
    lv_obj_set_hidden(mode_pill_half_r, true);
  }

  // The glyphs have different left bearings in the same font.
  const int mic_label_x = g_mic_connected ? 18 : 19;
  const int mic_ink_offset = g_mic_connected ? 5 : 2;
  const int mic_button_x = mic_left - mic_label_x - mic_ink_offset;
  lv_obj_t *mic = ghost_btn(scr, mic_button_x, tap_y,
                            menu_button_x - mic_button_x, tap_height);
  L(mic, mic_label_x, 11, &font_msr, g_mic_connected ? C_TEXT : C_MUT,
    g_mic_connected ? "\uE31D" : "\uE02B");
  lv_obj_add_event_cb(mic, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_VOICE);

  lv_obj_t *burger = ghost_btn(scr, menu_button_x, tap_y, tap_width, tap_height);
  L(burger, 18, 10, &font_msr, C_TEXT, "\uE5D2");
  lv_obj_add_event_cb(burger, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_SYSTEM);

  /* ---- humidity: outline droplet + value in the muted value
   * tone, centered ----
   * On the photo the humidity row sits at ~30% of the height and
   * the droplet is a thin OUTLINE, not the filled font glyph. */
  make_droplet(scr, 133, 134, C_MUT);
  lbl_hum = L(scr, 152, 131, &font_m24, C_MUT, "--%");

  /* ---- huge light temperature; tap opens Adjust ----
   * ecobee shows the bare number — no degree sign (owner photo).
   * font_huge is 128 px now: "73" = 154 px wide (photo ~146). */
  lbl_big = LctrW(scr, 0, 196, 320, &font_huge, C_TEXT, "--");
  lbl_main_room = LctrW(scr, 20, 306, 280, F_VALUE, C_MUT, "");
  lv_label_set_long_mode(lbl_main_room, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_hidden(lbl_main_room, true);

  lv_obj_t *tap = ghost_btn(scr, 20, 182, 280, 190);
  /* no pressed fill here (owner, 2026-12-10): on a 280x190 zone
   * over the big number it read as a grey slab, not feedback */
  lv_obj_set_style_bg_opa(tap, LV_OPA_TRANSP, LV_STATE_PRESSED);
  lv_obj_add_event_cb(tap, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_ADJUST);

  /* ---- setpoint pill (Heat/Cool/Auto only): mode accent outline,
   * running-state glyph + target value; tap opens Adjust ---- */
  sp_pill = mk_btn(scr);
  /* 128x46 (was 128x42): the report 03 touch-target floor is
   * 44 px; grown symmetrically around the old center (96,373),
   * so the pill's center does not move. */
  lv_obj_set_size(sp_pill, 128, 46); lv_obj_set_pos(sp_pill, 96, 350);
  style_pill(sp_pill, C_HEAT_HEX);
  /* Build 2: state glyphs from font_msr (fire EF55 / ac_unit
   * EB3B / thermostat F076) in place of the old file's
   * E80E/E3AC. The label sits at (17,9) so the ink centers
   * land on the pill's new middle (23): fire (31,23),
   * ac_unit (31,22), thermostat (31,22) — within 1 px. */
  sp_icon = L(sp_pill, 17, 9, &font_msr, C_HEAT, "\uEF55");
  sp_val = Lctr(sp_pill, &font_m24, C_HEAT, "70");
  /* The value sits 12 px right of center (room for the state
   * icon at the pill's left). Stored as the label's alignment
   * here at build, so LVGL reapplies it on every text change;
   * refresh_ui used to re-assert it on every pass (A1 moved it
   * here — same final position, asserted once). */
  lv_obj_align(sp_val, LV_ALIGN_CENTER, 12, 0);
  lv_obj_add_event_cb(sp_pill, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_ADJUST);

  /* active comfort profile name, centered under the setpoint
   * pill (owner, 2026-12-09: after picking Home in Comfort it
   * was not visible anywhere on the main screen WHICH profile
   * is active — the ecobee main screen names it). refresh_ui
   * keeps the word current ("Vacation" while vac_on). */
  lbl_main_prof = LctrW(scr, 0, 404, 320, F_VALUE, C_MUT, "Home");

  /* mode choice = centered modal card (ecobee-mode-picker.jpg),
   * built last so it opens above everything on this screen */
  static const char *dd_names[4] = {"Heat", "Cool", "Auto", "Off"};
  static const int dd_modes[4] = {1, 2, 3, 0};
  /* titleless on the main screen (owner, 2026-12-10): the pill
   * it opens from already names the mode */
  picker_build(scr, &pk_main_mode, 4, 64, dd_names, dd_modes, dd_row_cb, 280);
}

/* ================= STANDBY ================= */
static void standby_tap_cb(lv_event_t *e) {
  (void)e;
  if (S.pin_enabled) {
    S.pin_mode = 0;
    S.pin_buf[0] = 0;
    S.pin_note = 0;
    go(SCR_PIN);
  } else {
    go(SCR_MAIN);
  }
}
static void build_standby(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_STANDBY] = scr;
  style_screen(scr, STANDBY_BG);
  lv_obj_t *tap = mk_btn(scr);
  lv_obj_set_size(tap, 320, 480); lv_obj_set_pos(tap, 0, 0);
  lv_obj_set_style_bg_opa(tap, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(tap, 0, 0);
  lv_obj_set_style_radius(tap, 0, 0);
  lv_obj_add_event_cb(tap, standby_tap_cb, LV_EVENT_CLICKED, nullptr);
  sb_mode = L(scr, 16, 24, &font_m20, C_MUT, "Heating");
  sb_big = LctrW(scr, 0, 150, 320, &font_120, C_TEXT, "--");
  /* clock (owner, 2026-12-11): lower than build 26's y=300 and
   * BOLD — F_SET is the frozen set's bold display-digit face
   * (Nunito 700/40; font_44 was the light 300). AM/PM stays
   * font_m20, baseline-aligned by refresh_ui. */
  sb_time = LctrW(scr, 0, 338, 320, F_SET, C_MUT, "--:--");
  /* AM/PM for the 12-hour clock: smaller, beside the digits,
   * positioned by refresh_ui so the pair centers as a group.
   * Hidden in 24-hour mode and while the clock is invalid. */
  sb_ampm = L(scr, 0, 338, &font_m20, C_MUT, "");
  lv_obj_set_hidden(sb_ampm, true);
  sb_date = LctrW(scr, 0, 408, 320, &font_20, C_DIM, "");
}

/* ================= ADJUST =================
 * The ecobee adjust view: the setpoint big in the center with
 * round +/− stepper buttons in the mode accent (orange for heat,
 * cyan for cool — the measured mode accents). Auto shows both
 * setpoints stacked, each with its own accent. */
static void build_adjust(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_ADJUST] = scr;
  style_screen_grad(scr);
  make_title_header(scr, "Temperature");

  /* single-value block. Stepper geometry (owner defect,
   * 2026-12-08): the Ø54 buttons at centers 85/235 overlapped
   * the widest digits — "88" in font_120 spans ~144 px centered
   * (88..232), and the old rings reached x=112 and x=208, over
   * the ink. The single view now uses Ø64 buttons at centers
   * x=50 and x=270: rings span 18..82 and 238..302, clearing
   * the digits by ~6 px on each side. The DUAL block below
   * keeps its 2026-12-07 geometry (centers 85/235, Ø46): its
   * digits are font_set at half the size and never reach the
   * rings. The other screens' stepper rows keep their own
   * geometry too. */
  /* Vertical centering (owner, 2026-12-09): the value+steppers
   * group sat high — host-frame ink measurement put the single
   * digits' ink center at y=179 against the screen middle 240.
   * The whole block moves down 61 px so the digits' ink center
   * lands on y=240; the note in refresh follows it (383). */
  adj_single = lv_obj_create(scr);
  lv_obj_set_size(adj_single, 320, 210); lv_obj_set_pos(adj_single, 0, 151);
  style_plain_obj(adj_single);
  stepper_btns_col(adj_single, 18, 57, 64, &font_32, A_ADJ_M, A_ADJ_P, 220, C_HEAT_HEX,
                   &adj_m_btn, &adj_p_btn);
  /* the value is centered on the SCREEN axis x=160 (owner defect
   * 2026-12-04: "70" sat off-center): full-width label, optically
   * centered on the block's middle (buttons' axis is y=89) */
  adj_val = LctrW(adj_single, 0, 89 - lv_font_get_line_height(&font_120) / 2, 320,
                  &font_120, C_TEXT, "70");
  na_val.label = adj_val;

  /* dual-value block (Auto). Same narrowed stepper span as
   * the single block (centers 85 / 235). The Cool group sits
   * 24 px lower than the original layout (owner, 2026-12-07:
   * the two setpoints must read as two distinct blocks):
   * Heat stepper bottom -> Cool label top gap 30 -> 54 px,
   * group pitch (stepper tops, label tops) 114 -> 138 px.
   * The block is 254 tall so the dropped Cool row (bottom
   * 236) stays inside it, and refresh moves adj_note down
   * with the dual view (see the ADJUST refresh section). */
  /* Same centering for the dual block: the two digits' combined
   * ink center measured y=223.5, so the block moves down 17 px
   * (note in refresh follows it, 365). */
  adj_dual = lv_obj_create(scr);
  lv_obj_set_size(adj_dual, 320, 254); lv_obj_set_pos(adj_dual, 0, 97);
  style_plain_obj(adj_dual);
  lv_obj_set_hidden(adj_dual, true);
  /* Build 2: font_msr glyphs; positions keep the old ink
   * centers — fire (35,22), ac_unit (35,161) in block coords */
  L(adj_dual, 21, 8, &font_msr, C_HEAT, "\uEF55");
  L(adj_dual, 56, 14, &font_body, C_HEAT, "Heat");
  stepper_btns_col(adj_dual, 62, 52, 46, &font_24, A_ADJH_M, A_ADJH_P, 150, C_HEAT_HEX, nullptr, nullptr);
  adj_h_val = LctrW(adj_dual, 0, 75 - lv_font_get_line_height(F_SET) / 2, 320,
                    F_SET, C_TEXT, "70");
  na_h.label = adj_h_val;
  L(adj_dual, 21, 148, &font_msr, C_COOL, "\uEB3B");
  L(adj_dual, 56, 152, &font_body, C_COOL, "Cool");
  stepper_btns_col(adj_dual, 62, 190, 46, &font_24, A_ADJC_M, A_ADJC_P, 150, C_COOL_HEX, nullptr, nullptr);
  adj_c_val = LctrW(adj_dual, 0, 213 - lv_font_get_line_height(F_SET) / 2, 320,
                    F_SET, C_TEXT, "76");
  na_c.label = adj_c_val;

  adj_note = LctrW(scr, 0, 383, 320, &font_m20, C_MUT, "Hold until I change it manually");

  /* no Done button (owner, 2026-12-07: redundant next to the
   * header X): it only ever navigated to the main screen, which
   * the X already does. The steppers apply live on every tap and
   * save_state_if_changed() persists independently of any exit,
   * so nothing is lost by removing it. */
}

/* ================= MENU (ecobee pattern) =================
 * Ref ecobee-menu-general.jpg: "Main Menu" ExtraBold centered, X
 * top-left, section subtitle; bold white rows with chevrons and
 * hairline dividers; a row may carry an accent second line with
 * the current value; the 4-icon bottom bar is always present.
 * This screen IS the hub's General page (gear tab). The tree is
 * the manual's (MANUAL-UI-MAP.md) and NOTHING else: MAIN MENU
 * GENERAL = System / Comfort Settings / Schedule / Vacation /
 * Sensors / Reminders & Alerts / Settings. A former "Panel"
 * section (Fan / Time profiles / Weather rows) was removed by
 * the owner 2026-12-04: Fan is the bottom-bar fan tab, Weather
 * is the main screen's icon, and the profile editor hangs off
 * Schedule. The panel's own settings live under the Settings
 * row, as in the manual's tree. eco+ has no row: we have no
 * eco+ function, its slot is closed by Comfort Settings. */
static lv_obj_t *menu_row2(lv_obj_t *list, const char *name, lv_obj_t **sub, int target) {
  lv_obj_t *r = make_row(list, 66);
  name_cap(L(r, 16, 8, F_BODY, C_TEXT, name), 250);
  *sub = L(r, 16, 35, F_VALUE, C_CYAN, "");
  lv_obj_set_width(*sub, 250);
  one_line(*sub, F_VALUE);
  row_chev(r);
  lv_obj_add_event_cb(r, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)target);
  return r;
}
static lv_obj_t *menu_row1(lv_obj_t *list, const char *name, int target) {
  lv_obj_t *r = make_row(list, 58);
  name_cap(Llm(r, 16, F_BODY, C_TEXT, name), 250);
  row_chev(r);
  lv_obj_add_event_cb(r, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)target);
  return r;
}
static void build_menu(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_MENU] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "General", false);
  lv_obj_t *list = make_list(scr);

  /* the manual's tree, in its order — and nothing else */
  menu_row2(list, "System", &menu_val_system, SCR_SYSTEM);
  menu_row2(list, "Comfort Settings", &menu_val_comfort, SCR_COMFORT);
  menu_row1(list, "Schedule", SCR_SCHEDULE);
  menu_row1(list, "Vacation", SCR_VACATION);
  menu_row1(list, "Sensors", SCR_SENSORS);
  menu_row1(list, "Reminders & Alerts", SCR_REMINDERS);
  menu_row1(list, "Settings", SCR_SETTINGS);
  make_bottom_bar(scr, 3);
}

/* ================= SYSTEM (ecobee frame) =================
 * Ref ecobee-menu-system.jpg, one-to-one: "Main Menu" / "System"
 * header; centered bold "System Mode" label with a cyan-outlined
 * pill dropdown under it; "Comfort Setting" + pill; the cyan
 * equipment-status line under the pills; bottom icon bar. */
static void apply_profile(int p); /* defined with the comfort screen */

static void sys_mode_pill_cb(lv_event_t *e) {
  (void)e;
  picker_hide(&pk_sys_com);
  picker_toggle(&pk_sys_mode);
}
static void sys_com_pill_cb(lv_event_t *e) {
  (void)e;
  picker_hide(&pk_sys_mode);
  picker_toggle(&pk_sys_com);
}
static void sys_dd_mrow_cb(lv_event_t *e) {
  S.ui_mode = (int)(intptr_t)lv_event_get_user_data(e);
  if (S.ui_mode == 3) reconcile_auto_pairs();  /* Auto entry: one-shot gap fix */
  picker_hide(&pk_sys_mode);
  refresh_ui(true);
}
static void sys_dd_crow_cb(lv_event_t *e) {
  int p = (int)(intptr_t)lv_event_get_user_data(e);
  if (p == 3) {
    /* Manual (owner, 2026-12-09): Manual is a DERIVED display
     * state, not a stored pair, so there is nothing to load —
     * and until today there was also no way to CHOOSE it: a
     * user whose pair matched Home could not detach from the
     * profile without changing temperatures. Picking Manual
     * sets the system mode to Off. The derivation (non-Auto ->
     * Manual) then shows Manual everywhere, the pair stays
     * untouched, and the user picks Heat/Cool himself from
     * there — which keeps showing Manual, per the same rule. */
    S.ui_mode = 0;   /* Off */
  } else {
    apply_profile(p);
  }
  picker_hide(&pk_sys_com);
  refresh_ui(true);
}
static lv_obj_t *sys_pill(lv_obj_t *scr, int y, lv_obj_t **val, const char *init,
                          lv_event_cb_t cb) {
  /* photo (ecobee-system-live2.jpg): pill ~62% of the width =
   * 200 px on our 320, centered; value LEFT-aligned with
   * padding, bold chevron-down at the right inside the pill */
  lv_obj_t *p = mk_btn(scr);
  lv_obj_set_size(p, 200, 42); lv_obj_set_pos(p, 60, y);
  style_pill(p, C_CYAN_HEX);
  *val = Llm(p, 16, &font_m24, C_TEXT, init);
  lv_obj_set_width(*val, 140);
  one_line(*val, &font_m24);
  static const lv_point_precise_t cdn[3] = {{2, 2}, {10, 9}, {18, 2}};
  lv_obj_t *ch = mk_line(p, cdn, 3, 3, C_TEXT);
  lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -14, 0);
  lv_obj_add_event_cb(p, cb, LV_EVENT_CLICKED, nullptr);
  return p;
}
static void build_system(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_SYSTEM] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "System", false);

  LctrW(scr, 0, 100, 320, &font_b24, C_TEXT, "System Mode");
  sys_pill(scr, 132, &sys_mode_val, "Heat", sys_mode_pill_cb);

  LctrW(scr, 0, 196, 320, &font_b24, C_TEXT, "Comfort Setting");
  sys_pill(scr, 228, &sys_com_val, "Home", sys_com_pill_cb);

  sys_status = LctrW(scr, 0, 302, 320, &font_m24, C_CYAN, "");

  make_bottom_bar(scr, 0);

  /* both choices are centered modal cards (ecobee-mode-picker
   * pattern), built last so they open above everything */
  static const char *mnames[4] = {"Heat", "Cool", "Auto", "Off"};
  static const int mvals[4] = {1, 2, 3, 0};
  picker_build(scr, &pk_sys_mode, 4, 52, mnames, mvals, sys_dd_mrow_cb);
  static const char *cnames[4] = {"Home", "Away", "Sleep", "Manual"};
  static const int cvals[4] = {0, 1, 2, 3};
  picker_build(scr, &pk_sys_com, 4, 52, cnames, cvals, sys_dd_crow_cb);
}

/* ================= FAN (owner photo ecobee-fan-live.jpg) =================
 * The ecobee Fan Mode page, one-to-one: "Main Menu" / "Fan Mode"
 * header; a WIDE SEGMENTED CONTROL [Auto | On] (the picked
 * segment is filled LIGHT with DARK text); a centered
 * explanatory text; a "N min / hr" pill that opens a modal card
 * of circulation values.
 * Semantics mapping (ours -> ecobee): segment Auto = FAN_AUTO;
 * segment On = the fan runs continuously at Low (FAN_LOW). If a
 * speed (Low/Med/High) is set, the segment shows On — the speed
 * itself is not lost, it is simply not this page's control. */
static void fan_seg_cb(lv_event_t *e) {
  int on = (int)(intptr_t)lv_event_get_user_data(e);
  if (on) { if (S.fan_mode == 0) S.fan_mode = 1; }  /* On from Auto = Low */
  else S.fan_mode = 0;
  refresh_ui(true);
}
static void fan_circ_pill_cb(lv_event_t *e) {
  (void)e;
  picker_toggle(&pk_fan_circ);
}
static void circ_row_cb(lv_event_t *e) {
  S.circ_min = (int)(intptr_t)lv_event_get_user_data(e);
  picker_hide(&pk_fan_circ);
  refresh_ui(true);
}
static void build_fan(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_FAN] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Fan Mode", false);

  /* segmented control [Auto | On], 250x48 centered */
  lv_obj_t *seg = lv_obj_create(scr);
  lv_obj_set_size(seg, 250, 48); lv_obj_set_pos(seg, 35, 92);
  lv_obj_set_style_bg_opa(seg, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(seg, 2, 0);
  lv_obj_set_style_border_color(seg, C_CYAN, 0);
  lv_obj_set_style_radius(seg, 14, 0);
  lv_obj_set_style_pad_all(seg, 0, 0);
  lv_obj_set_scrollable(seg, false);
  static const char *segn[2] = {"Auto", "On"};
  for (int i = 0; i < 2; i++) {
    lv_obj_t *b = mk_btn(seg);
    /* The halves fill the segment's interior EXACTLY (246x44
     * inside the 2 px border), so the positions are (0,0) and
     * (123,0): child coordinates resolve from the parent's
     * CONTENT origin (inside the border), not from its outer
     * corner. This code used to pass (2,2) on the outer-corner
     * assumption (owner defect 2026-12-08, host-render pixel
     * pass): each half sat 2 px too low and too far right —
     * a 2 px black slit between the top border and the
     * selected fill, the fill's bottom and right 2 px clipped
     * by the segment, the border's corner antialiasing left
     * floating in the slit as a stray bright speck over the
     * Auto half, and both words riding 2 px low in the
     * segment, reading as if they did not fit its height. */
    lv_obj_set_size(b, 123, 44);
    lv_obj_set_pos(b, i * 123, 0);
    lv_obj_set_style_radius(b, 11, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    fan_seg_lbl[i] = Lctr(b, &font_m24, C_TEXT, segn[i]);
    /* One-line discipline, same as one_line() but CLIP: the
     * words fit by design and must never wrap or scroll; the
     * explicit height (one line of font_m24) keeps the label
     * box inside the half and centers the text by its line
     * box (Lctr already aligned it to the button's center). */
    lv_obj_set_height(fan_seg_lbl[i], lv_font_get_line_height(&font_m24));
    lv_label_set_long_mode(fan_seg_lbl[i], LV_LABEL_LONG_CLIP);
    fan_seg_btn[i] = b;
    lv_obj_add_event_cb(b, fan_seg_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }

  /* centered explanation, composed by refresh from the state */
  fan_note = LctrW(scr, 20, 168, 280, &font_20, C_TEXT, "");
  lv_obj_set_style_text_align(fan_note, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(fan_note, LV_LABEL_LONG_WRAP);

  /* circulation pill -> modal card of values */
  lv_obj_t *p = mk_btn(scr);
  lv_obj_set_size(p, 170, 44); lv_obj_set_pos(p, 75, 322);
  style_pill(p, C_CYAN_HEX);
  fan_circ_val = Lctr(p, &font_m24, C_TEXT, "15 min / hr");
  static const lv_point_precise_t cdn[3] = {{2, 2}, {10, 9}, {18, 2}};
  lv_obj_t *ch = mk_line(p, cdn, 3, 3, C_TEXT);
  lv_obj_align(ch, LV_ALIGN_RIGHT_MID, -14, 0);
  lv_obj_add_event_cb(p, fan_circ_pill_cb, LV_EVENT_CLICKED, nullptr);

  make_bottom_bar(scr, 1);

  static const char *cnames[7] = {"0 min / hr", "5 min / hr", "10 min / hr",
                                  "15 min / hr", "20 min / hr", "25 min / hr", "30 min / hr"};
  static const int cvals[7] = {0, 5, 10, 15, 20, 25, 30};
  picker_build(scr, &pk_fan_circ, 7, 46, cnames, cvals, circ_row_cb);
}

/* ================= SCHEDULE =================
 * The ecobee-canonical entry (General -> Schedule). The old
 * separate "Time profiles" list screen duplicated this page
 * (owner 2026-12-04: "no difference — remove it"), so it is
 * GONE: tapping a period band here opens that period's setpoint
 * editor directly, and the profiles on/off toggle that lived on
 * the list moved onto this page under the bands. */
static void prof_row_cb(lv_event_t *e) {
  S.prof_edit = (int)(intptr_t)lv_event_get_user_data(e);
  go(SCR_PROFEDIT);
}
static void build_schedule(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_SCHEDULE] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Schedule", true);
  static const char *dn[7] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
  for (int i = 0; i < 7; i++)
    sch_d[i] = LctrW(scr, 8 + i * 44, 80, 44, &font_20, C_MUT, dn[i]);
  struct Band { lv_obj_t **lbl; int y; uint32_t col; const char *init; int edit; };
  /* Band pitch 80, blocks 30 px tall: the original layout.
   * A compressed pitch (74 / 28) lived here for one build
   * (2026-12-09) to pay for the stacked 88 px toggle row;
   * the toggle is single-line again, so the bands got their
   * room back. */
  Band bands[3] = {
    {&sch_night, 116, 0x14406E, "Night · 0:00–10:00", 2},
    {&sch_day, 196, C_CYAN_HEX, "Day · 10:00–17:30", 0},
    {&sch_eve, 276, 0xC77414, "Evening · 17:30–24:00", 1},
  };
  for (int b = 0; b < 3; b++) {
    *bands[b].lbl = L(scr, 10, bands[b].y, &font_20, C_MUT, bands[b].init);
    for (int i = 0; i < 7; i++) {
      lv_obj_t *blk = lv_obj_create(scr);
      lv_obj_set_size(blk, 40, 30);
      lv_obj_set_pos(blk, 10 + i * 44, bands[b].y + 24);
      lv_obj_set_style_bg_color(blk, lv_color_hex(bands[b].col), 0);
      lv_obj_set_style_bg_opa(blk, LV_OPA_COVER, 0);
      lv_obj_set_style_border_width(blk, 0, 0);
      lv_obj_set_style_radius(blk, 8, 0);
      lv_obj_set_style_pad_all(blk, 0, 0);
      lv_obj_set_scrollable(blk, false);
    }
    /* the whole band (label + day blocks) is the tap target
     * into the period's editor */
    lv_obj_t *tap = ghost_btn(scr, 0, bands[b].y - 4, 320, 58);
    lv_obj_add_event_cb(tap, prof_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)bands[b].edit);
  }
  LctrW(scr, 0, 342, 320, &font_18, C_DIM, "Tap a period to edit its setpoints");

  /* the profiles master switch, inherited from the removed
   * Time profiles list — a single-line toggle row (owner,
   * 2026-12-09), like every toggle row */
  lv_obj_t *trow = lv_obj_create(scr);
  lv_obj_set_size(trow, 320, 54); lv_obj_set_pos(trow, 0, 372);
  style_rowbtn(trow, DIVIDER);
  lv_obj_set_scrollable(trow, false);
  name_cap(Llm(trow, 16, &font_body, C_TEXT, "Time profiles on"), 216);
  make_toggle(trow, 240, 5, &S.profiles_on, TG_PROFILES, "Off");
  lv_obj_t *note = Lwrap(scr, 16, 434, 288,
      "At a period boundary the period pair becomes the live pair.");
  lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);
}

/* ================= PROFILE EDITOR ================= */
static void build_profedit(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_PROFEDIT] = scr;
  style_screen_grad(scr);
  pe_title = make_menu_header(scr, "Day", true);

  /* centered ecobee detail pattern: bold label, stepper pill
   * row under it. The whole pair block is centered on the
   * screen (owner, 2026-12-09, the same ask as the Adjust
   * screen): measured on the host frame, the block's ink ran
   * y=91..273 (center 182), so every element sits 58 px lower
   * than the original layout and the ink center lands on
   * y=240. The block's internal composition is unchanged. */
  LctrW(scr, 0, 146, 320, &font_b24, C_HEAT, "Heat");
  stepper_btns_col(scr, 58, 178, 46, &font_32, A_PEH_M, A_PEH_P, 158, C_HEAT_HEX, nullptr, nullptr);
  pe_h_val = step_val(scr, 112, 186, 96, &font_32, "70°");

  LctrW(scr, 0, 254, 320, &font_b24, C_COOL, "Cool");
  stepper_btns_col(scr, 58, 286, 46, &font_32, A_PEC_M, A_PEC_P, 158, C_COOL_HEX, nullptr, nullptr);
  pe_c_val = step_val(scr, 112, 294, 96, &font_32, "74°");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= COMFORT PROFILES ================= */
/* Shared with the System screen's Comfort Setting pill:
 * Home/Away/Sleep load their pair, Manual (3) only marks the
 * profile — the live pair stays as the user set it. Picking a
 * profile also puts the system into Auto (owner rule,
 * 2026-12-09): the comfort profiles are Auto-mode activities,
 * and the coupling runs both ways — picking Heat/Cool on the
 * System screen shows Manual in Comfort (that half needs no
 * code here: the DISPLAYED profile is derived, see
 * derived_profile() above refresh_ui()). */
static void apply_profile(int p) {
  if (p == 0) { S.heat_sp = S.home_h; S.cool_sp = S.home_c; }
  else if (p == 1) { S.heat_sp = S.away_h; S.cool_sp = S.away_c; }
  else if (p == 2) { S.heat_sp = S.sleep_h; S.cool_sp = S.sleep_c; }
  S.ui_mode = 3;   /* Auto */
}
static void comfort_cb(lv_event_t *e) {
  apply_profile((int)(intptr_t)lv_event_get_user_data(e));
  refresh_ui(true);
}
static void build_comfort(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_COMFORT] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Comfort", true);
  struct C { const char *name; lv_obj_t **val; const char *init; int y; };
  C cs[3] = {
    {"Home", &com_t_home, "72° / 76°", 84},
    {"Away", &com_t_away, "62° / 82°", 180},
    {"Sleep", &com_t_sleep, "68° / 78°", 276},
  };
  for (int i = 0; i < 3; i++) {
    lv_obj_t *card = lv_obj_create(scr);
    lv_obj_set_size(card, 288, 84); lv_obj_set_pos(card, 16, cs[i].y);
    lv_obj_set_style_bg_color(card, lv_color_hex(PANEL_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(CARD_BD), 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_clickable(card, true);
    /* stacked card (owner, 2026-12-09, the approved renders):
     * name on its own line with the "heat / cool" caption at
     * its right end, the pair value under the name at full
     * width. The ACTIVE card is marked three ways: the accent
     * border refresh paints, the "Now:" line under the cards,
     * and a check at the value line's right end — the MSR set
     * has no check glyph, so the check is the montserrat OK
     * the Sensors screen already uses for its selection. */
    lv_obj_t *cnm = L(card, 14, 10, F_BODY, C_TEXT, cs[i].name);
    lv_obj_set_width(cnm, 190);
    one_line(cnm, F_BODY);
    lv_obj_t *cap = L(card, 0, 0, &font_18, C_MUT, "heat / cool");
    lv_obj_align(cap, LV_ALIGN_TOP_RIGHT, -14, 14);
    *cs[i].val = L(card, 14, 38, F_VALUE, C_MUT, cs[i].init);
    lv_obj_set_width(*cs[i].val, 260);
    lv_label_set_long_mode(*cs[i].val, LV_LABEL_LONG_MODE_WRAP);
    com_chks[i] = L(card, 0, 0, &lv_font_montserrat_20, C_CYAN, LV_SYMBOL_OK);
    lv_obj_align(com_chks[i], LV_ALIGN_TOP_RIGHT, -14, 40);
    lv_obj_set_hidden(com_chks[i], true);
    com_cards[i] = card;
    row_guard_attach(card);   /* travel guard, same as the list rows */
    lv_obj_add_event_cb(card, comfort_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  com_active = LctrW(scr, 0, 376, 320, &font_m20, C_TEXT, "Now: Home");
  LctrW(scr, 0, 402, 320, &font_18, C_DIM, "Tap a card to activate the profile");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= SENSORS ================= */
static void sensor_row_cb(lv_event_t *e) {
  S.ref_source = (int)(intptr_t)lv_event_get_user_data(e);
  refresh_ui(true);
}
static void sensor_ble_cb(lv_event_t *e) {
  (void)e;
  go(SCR_BLESENS);
}
static void sensor_remove_cb(lv_event_t *e) {
  int slot = (int)(intptr_t)lv_event_get_user_data(e);
  if (!ble_clear(slot)) return;
  if (S.ref_source == room_source(slot)) S.ref_source = panel_reference::kAverage;
  refresh_ui(true);
}
static void build_sensors(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_SENSORS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Sensors", true);
  lv_obj_t *list = make_list(scr);

  lv_obj_t *add = make_row(list, 48);
  Llm(add, 16, F_BODY, C_TEXT, "Add sensor");
  lv_obj_add_event_cb(add, sensor_ble_cb, LV_EVENT_CLICKED, nullptr);

  for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot) {
    int source = room_source(slot);
    lv_obj_t *r = sen_rows[source] = make_row(list, STACK_INFO_H);
    sen_names[slot] = stack_name(r, "");
    name_cap(sen_names[slot], 180);
    sen_vals[source] = stack_value(r, "");
    set_hidden_if(r, true);
    sen_chks[source] = row_chk(r, -94, true);
    lv_obj_set_y(sen_chks[source], -10);
    lv_obj_add_event_cb(r, sensor_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)source);
    lv_obj_t *remove = mk_btn(r);
    lv_obj_set_size(remove, 84, 42);
    lv_obj_align(remove, LV_ALIGN_RIGHT_MID, -8, -10);
    lv_obj_set_style_bg_opa(remove, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(remove, 0, 0);
    Lctr(remove, &font_18, C_MUT, "Remove");
    row_guard_attach(remove);
    lv_obj_add_event_cb(remove, sensor_remove_cb, LV_EVENT_CLICKED, (void *)(intptr_t)slot);
  }
  for (int source = 2; source <= 3; ++source) {
    lv_obj_t *r = sen_rows[source] = make_row(list, STACK_INFO_H);
    stack_name(r, source == 2 ? "Thermostat (wall)" : "Average of all");
    sen_vals[source] = stack_value(r, "");
    set_hidden_if(r, true);
    sen_chks[source] = row_chk(r, -12, true);
    lv_obj_set_y(sen_chks[source], -10);
    lv_obj_add_event_cb(r, sensor_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)source);
  }
  make_bottom_bar(scr, 3);
}

/* ================= VACATION ================= */
static void build_vacation(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_VACATION] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Vacation", true);
  lv_obj_t *list = make_list(scr);

  lv_obj_t *trow = make_line_row(list, 54);
  name_cap(Llm(trow, 16, &font_body, C_TEXT, "Vacation mode"), 216);
  make_toggle(trow, 240, 5, &S.vac_on, TG_VAC, "Off");

  struct V { const char *name; lv_obj_t **val; const char *init; int am, ap; };
  V vs[3] = {
    {"Days", &lbl_vac_days, "7", A_VD_M, A_VD_P},
    {"Keep at or above", &lbl_vac_h, "55°", A_VH_M, A_VH_P},
    {"Keep at or below", &lbl_vac_c, "85°", A_VC_M, A_VC_P},
  };
  for (int i = 0; i < 3; i++) {
    /* stacked stepper row: label line, then the − / + pair
     * pulled in around the center (x=65, +150), the value
     * ink-centered at x=160 in the span between them
     * (owner, 2026-12-09) */
    lv_obj_t *r = make_line_row(list, 84);
    stack_name(r, vs[i].name);
    stepper_btns(r, 65, STACK_CTRL_Y, 40, &font_24, vs[i].am, vs[i].ap, 150);
    *vs[i].val = step_val(r, 105, STACK_CTRL_Y + (40 - lv_font_get_line_height(&font_24)) / 2,
                          110, &font_24, vs[i].init);
  }
  Lfootnote(list,
      "While vacation is on, the vacation pair rules the main screen. Turn it off with the same switch.");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= REMINDERS ================= */
static void reset_filter_cb(lv_event_t *e) {
  (void)e;
  S.filter_hours = 0.0f;
  refresh_ui(true);
}
static void build_reminders(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_REMINDERS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Reminders", true);
  lv_obj_t *list = make_list(scr);

  lv_obj_t *frow = make_line_row(list, STACK_INFO_H);
  stack_name(frow, "Furnace filter");
  lbl_filter_val = stack_value(frow, "0 of 1000 h");

  lv_obj_t *brow = lv_obj_create(list);
  lv_obj_set_width(brow, lv_pct(100)); lv_obj_set_height(brow, 28); lv_obj_set_flex_grow(brow, 0);
  style_plain_obj(brow);
  bar_filter = lv_bar_create(brow);
  lv_obj_set_size(bar_filter, 288, 12); lv_obj_set_pos(bar_filter, 16, 8);
  lv_bar_set_range(bar_filter, 0, 1000);
  lv_bar_set_value(bar_filter, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(bar_filter, lv_color_hex(CARD_BD), LV_PART_MAIN);
  lv_obj_set_style_radius(bar_filter, 6, LV_PART_MAIN);
  lv_obj_set_style_bg_color(bar_filter, C_GREEN, LV_PART_INDICATOR);
  lv_obj_set_style_radius(bar_filter, 6, LV_PART_INDICATOR);

  lv_obj_t *rrow = make_line_row(list, 54);
  lv_obj_t *rst = mk_btn(rrow);
  lv_obj_set_size(rst, 170, 38); lv_obj_set_pos(rst, 16, 8);
  style_pill(rst, C_CYAN_HEX);
  Lctr(rst, &font_18, C_TEXT, "Reset filter");
  lv_obj_add_event_cb(rst, reset_filter_cb, LV_EVENT_CLICKED, nullptr);

  struct R { const char *name; lv_obj_t **val; const char *init; int am, ap; };
  R rs[4] = {
    {"Call without heat, min", &lbl_wd_noheat, "15", A_WN_M, A_WN_P},
    {"Long call — turn off, min", &lbl_wd_long, "45", A_WL_M, A_WL_P},
    {"Alert: home below", &lbl_alert_low, "55°", A_AL_M, A_AL_P},
    {"Alert: humidity above", &lbl_alert_hum, "60%", A_AH_M, A_AH_P},
  };
  for (int i = 0; i < 4; i++) {
    /* stacked stepper row with the smaller 34 px buttons
     * this screen always had (78 px row); the buttons keep
     * their 8 px extended click area and sit pulled in
     * around the center like the other stepper rows
     * (x=68, +150; the widest value here is "60%") */
    lv_obj_t *r = make_line_row(list, 78);
    stack_name(r, rs[i].name);
    lv_obj_t *mn = nullptr, *pl = nullptr;
    stepper_btns_col(r, 68, STACK_CTRL_Y, 34, &font_24, rs[i].am, rs[i].ap, 150,
                     C_CYAN_HEX, &mn, &pl);
    lv_obj_set_ext_click_area(mn, 8);
    lv_obj_set_ext_click_area(pl, 8);
    *rs[i].val = step_val(r, 102, STACK_CTRL_Y + (34 - lv_font_get_line_height(&font_24)) / 2,
                          116, &font_24, rs[i].init);
  }
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= WEATHER (Open-Meteo by ZIP, 2026-12-09) ====
 * Data comes from src/net.cpp (Open-Meteo, free, no key): the
 * ZIP (stored in NVS) resolves to coordinates + place name,
 * and the forecast answers current temperature, condition and
 * today's high/low in Fahrenheit. This screen shows the ZIP
 * row (tap -> SCR_ZIP keypad) over the current conditions;
 * without a ZIP or data it says so plainly — no fake values. */
static void wx_zip_row_cb(lv_event_t *e) {
  (void)e;
  if (zip_ta) lv_textarea_set_text(zip_ta, g_wx_zip);
  go(SCR_ZIP);
}
static void build_weather(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_WEATHER] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Weather", false);
  lv_obj_t *zr = mk_btn(scr);
  lv_obj_set_size(zr, 320, STACK_INFO_H); lv_obj_set_pos(zr, 0, 84);
  style_rowbtn(zr, DIVIDER);
  stack_name(zr, "ZIP code");
  wx_zip_val = stack_value(zr, "Not set");
  row_chev(zr);
  lv_obj_add_event_cb(zr, wx_zip_row_cb, LV_EVENT_CLICKED, nullptr);
  wx_temp = LctrW(scr, 0, 176, 320, &font_44, C_TEXT, "--");
  wx_cond = LctrW(scr, 0, 240, 320, &font_m20, C_MUT, "Set ZIP code");
  wx_place = LctrW(scr, 0, 272, 320, &font_18, C_MUT, "");
  lv_label_set_long_mode(wx_place, LV_LABEL_LONG_MODE_CLIP);
  wx_hilo = LctrW(scr, 0, 300, 320, &font_18, C_MUT, "");
  wx_note = Lnote_ctr(scr, 30, 344, 260,
      "Weather by Open-Meteo (free, no account). It refreshes every 30 minutes while Wi-Fi is connected.");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= BRIGHTNESS ================= */
static void build_brightness(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_BRIGHTNESS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Brightness", true);
  lv_obj_t *list = make_list(scr);
  /* stacked stepper row, same layout as the Vacation rows.
   * The value is the bare percent number, like the other
   * stepper values; the Settings list keeps the "%" form. */
  lv_obj_t *brow = make_line_row(list, 84);
  stack_name(brow, "Level");
  stepper_btns(brow, 65, STACK_CTRL_Y, 40, &font_24, A_BR_M, A_BR_P, 150);
  lbl_bright_val = step_val(brow, 105, STACK_CTRL_Y + (40 - lv_font_get_line_height(&font_24)) / 2,
                            110, &font_24, "85");
  /* lux readout row: shown only while the TSL2591 answers —
   * no "not connected" line (owner, 2026-12-10) */
  lv_obj_t *lrow = lv_obj_create(list);
  lux_row = lrow;
  lv_obj_set_width(lrow, lv_pct(100)); lv_obj_set_height(lrow, 34); lv_obj_set_flex_grow(lrow, 0);
  style_plain_obj(lrow);
  lv_obj_set_hidden(lrow, true);
  lbl_lux_val = L(lrow, 30, 4, &font_20, C_MUT, "");
  /* B4: fixed width for a per-second value — the lux text
   * changes length as the reading moves ("Now: 98 lx" vs
   * "Now: 1024 lx"), and a
   * content-sized label re-ran its own layout on every change.
   * 260 px holds the longest form at font_20; CLIP, never
   * scroll, for a status readout. */
  lv_obj_set_width(lbl_lux_val, 260);
  lv_label_set_long_mode(lbl_lux_val, LV_LABEL_LONG_MODE_CLIP);
  lv_obj_t *trow = make_line_row(list, 54);
  /* "Auto light" (owner, 2026-12-09): the full "Auto from
   * light sensor" overran its 216 px cap on the physical
   * panel and ran under the pill ("...sensc"), whatever the
   * host frame's 1 px of slack said — the bench photo is the
   * authority. The footnote below keeps the full explanation. */
  name_cap(Llm(trow, 16, &font_body, C_TEXT, "Auto light"), 216);
  make_toggle(trow, 240, 5, &S.bright_auto, TG_BAUTO, "On");
  Lfootnote(list,
      "A manual level set here turns auto off. Auto uses the TSL2591 light sensor when it is connected.");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= VOLUME =================
 * The panel's ONE slider (owner, 2026-12-09, consolidated the
 * same day): this screen is the MASTER volume — one value for
 * every sound the thermostat makes (voice, chimes, alerts).
 * The slider spent its first hours on the Voice screen
 * (PR #16); the owner then consolidated volume into this
 * screen as the single place, and the Voice slider was
 * removed again. The control itself is the PR #16 slider
 * unchanged — thin track, round light knob, no end glyphs
 * (neither icon set carries a volume glyph) — driving
 * S.vol_pct 0..100: a drag applies immediately and persists
 * through the same gated save as every other edit. */
static void vol_slider_cb(lv_event_t *e) {
  lv_obj_t *s = lv_event_get_target_obj(e);
  S.vol_pct = (int)lv_slider_get_value(s);
  refresh_ui(true);
}
static void build_volume(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_VOLUME] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Volume", true);
  lv_obj_t *list = make_list(scr);
  /* stacked row: the "Level" name line, the slider under it
   * at the PR #16 geometry (232x20, x=44 on the screen axis —
   * inside this full-width row the same absolute position). */
  lv_obj_t *vrow = make_line_row(list, 84);
  stack_name(vrow, "Level");
  lv_obj_t *sl = lv_slider_create(vrow);
  vol_slider = sl;
  lv_slider_set_range(sl, 0, 100);
  lv_slider_set_value(sl, S.vol_pct, LV_ANIM_OFF);
  lv_obj_set_size(sl, 232, 20);
  lv_obj_set_pos(sl, 44, 42);
  lv_obj_set_style_bg_color(sl, lv_color_hex(TOG_OFF), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_border_width(sl, 0, LV_PART_MAIN);
  lv_obj_set_style_shadow_width(sl, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_top(sl, 7, LV_PART_MAIN);
  lv_obj_set_style_pad_bottom(sl, 7, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, C_CYAN, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, lv_color_hex(SEL_LIGHT), LV_PART_KNOB);
  lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_KNOB);
  lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_KNOB);
  lv_obj_set_style_border_width(sl, 0, LV_PART_KNOB);
  lv_obj_set_style_shadow_width(sl, 0, LV_PART_KNOB);
  lv_obj_set_style_pad_all(sl, 7, LV_PART_KNOB);
  lv_obj_add_event_cb(sl, vol_slider_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  Lfootnote(list,
      "One volume for every sound the thermostat makes — voice, chimes and alerts. The value is saved.");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= WI-FI (provisioning, 2026-12-09) =================
 * The panel's Wi-Fi screens are REAL provisioning (owner
 * requirement, 2026-12-05): the network is picked on the panel,
 * the password is typed on the panel keyboard (SCR_WIFIPW), and
 * credentials live only in NVS — the radio work itself lives in
 * src/net.cpp behind the globals in net.h; these screens only
 * read state and issue requests.
 *
 * Two screens (owner, 2026-12-10: the scan rows stacked under
 * the status rows read as one cluttered page):
 *  - SCR_WIFI: the four stacked info rows (Status / Network /
 *    Signal / IP), an error line after a failed attempt, and
 *    the "Networks" row that opens the list;
 *  - SCR_WIFINETS: a "Scan again" row carrying the search
 *    state, then one stacked row per found network (pool of
 *    WIFI_SCAN_MAX, refilled whenever net.cpp bumps
 *    g_scan_gen). Entering it starts a scan (nav_load_now).
 * Picking a network returns to SCR_WIFI, which shows the
 * attempt's outcome. */
static char wifi_pw_target[33] = "";

/* back to `idx` if it is on the back stack, else a plain back */
static void go_back_to(int idx) {
  for (int k = nav_sp - 1; k >= 0; k--) {
    if (nav_stack[k] == idx) { nav_sp = k + 1; break; }
  }
  go_back();
}

static void wifi_net_row_cb(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i < 0 || i >= wifi_shown_count) return;
  if (wifi_shown[i].secured) {
    wifi_pw_open(wifi_shown[i].ssid);
    go(SCR_WIFIPW);
  } else {
    net_request_connect(wifi_shown[i].ssid, "");
    go_back_to(SCR_WIFI);
  }
}
static void wifi_networks_cb(lv_event_t *e) {
  (void)e;
  go(SCR_WIFINETS);
}
static void wifi_rescan_cb(lv_event_t *e) {
  (void)e;
  net_request_scan();
}
static constexpr int WIFI_SIGNAL_H = 17;

/* Anchor the glyph at TOP_LEFT or TOP_RIGHT so the bars share a baseline. */
static void sig_bars_make(lv_obj_t *parent, lv_align_t al, int x, int top, lv_obj_t *bars[4]) {
  for (int b = 0; b < 4; b++) {
    lv_obj_t *bar = lv_obj_create(parent);
    style_plain_obj(bar);
    lv_obj_set_clickable(bar, false);
    int h = WIFI_SIGNAL_H - (3 - b) * 4;
    lv_obj_set_size(bar, 4, h);
    lv_obj_set_style_radius(bar, 1, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, C_DIM, 0);
    int bx = (al == LV_ALIGN_TOP_RIGHT) ? x - (3 - b) * 6 : x + b * 6;
    lv_obj_align(bar, al, bx, top + WIFI_SIGNAL_H - h);
    bars[b] = bar;
  }
}
static int signal_level(int rssi) {
  return rssi == 0 ? 0 : rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : 1;
}
static void sig_bars_set(lv_obj_t *const bars[4], int level) {
  for (int b = 0; b < 4; b++) {
    lv_color_t color = b < level ? C_TEXT : C_DIM;
    if (bars[b] && !lv_color_eq(lv_obj_get_style_bg_color(bars[b], LV_PART_MAIN), color))
      lv_obj_set_style_bg_color(bars[b], color, 0);
  }
}
static void sig_bars_show(lv_obj_t *const bars[4], bool on) {
  for (int b = 0; b < 4; b++) set_hidden_if(bars[b], !on);
}

static void build_wifi(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_WIFI] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Wi-Fi", true);
  lv_obj_t *list = make_list(scr);
  struct R { const char *name; lv_obj_t **val; const char *init; };
  R rs[4] = {
    {"Status", &lbl_wifi_status, "Not connected"},
    {"Network", &lbl_wifi_ssid, "—"},
    {"Signal", &lbl_wifi_sig, "—"},
    {"IP address", &lbl_wifi_ip, "—"},
  };
  for (int i = 0; i < 4; i++) {
    lv_obj_t *r = make_line_row(list, STACK_INFO_H);
    stack_name(r, rs[i].name);
    lv_obj_t *v = stack_value(r, rs[i].init);
    if (rs[i].val) *rs[i].val = v;
    if (rs[i].val == &lbl_wifi_sig) {
      /* the signal value is the bar glyph where the value text
       * starts; "—" shows only while unconnected */
      sig_bars_make(r, LV_ALIGN_TOP_LEFT, 16, STACK_VAL_Y + 3, wifi_sig_bar);
      sig_bars_show(wifi_sig_bar, false);
    }
  }
  /* the network name is the ONE clipped value in the UI
   * (owner, 2026-12-09): an SSID can run 32 chars, and this
   * is the sanctioned exception to the wrap rule */
  lv_label_set_long_mode(lbl_wifi_ssid, LV_LABEL_LONG_MODE_CLIP);

  /* failure line: hidden unless the last attempt failed;
   * refresh_ui fills and shows it (state FAILED) */
  wifi_err_lbl = L(list, 0, 0, F_VALUE, C_RED, "");
  lv_obj_set_width(wifi_err_lbl, 288);
  lv_obj_set_style_pad_left(wifi_err_lbl, 16, 0);
  lv_obj_set_style_margin_top(wifi_err_lbl, 10, 0);
  lv_label_set_long_mode(wifi_err_lbl, LV_LABEL_LONG_MODE_CLIP);
  lv_obj_set_hidden(wifi_err_lbl, true);

  /* "Networks" opens the list screen: "Choose a network" when
   * unconnected, "Change network" when connected */
  lv_obj_t *ar = make_row(list, STACK_INFO_H);
  stack_name(ar, "Networks");
  wifi_act_val = stack_value(ar, "Choose a network");
  row_chev(ar);
  lv_obj_add_event_cb(ar, wifi_networks_cb, LV_EVENT_CLICKED, nullptr);
  Lfootnote(list,
      "Credentials are stored on the panel. Wi-Fi provides weather by ZIP and firmware updates from Settings.");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}
static void build_wifinets(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_WIFINETS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Networks", true);
  lv_obj_t *list = make_list(scr);

  /* rescan row; its value line is the search state
   * ("Searching..." / "N networks found") */
  lv_obj_t *ar = make_row(list, STACK_INFO_H);
  stack_name(ar, "Scan again");
  wifi_scan_val = stack_value(ar, "Searching...");
  lv_obj_add_event_cb(ar, wifi_rescan_cb, LV_EVENT_CLICKED, nullptr);

  /* scan-result rows (owner, 2026-12-10): ONE compact line —
   * the SSID in the regular-weight note font, cut with "..."
   * when long, and a monochrome 4-bar signal glyph on the
   * right. No dBm / secured text. The connected network's
   * name is drawn in the accent colour. Fixed pool, hidden
   * until refresh has results to show. */
  constexpr int row_h = 46;
  for (int i = 0; i < WIFI_SCAN_MAX; i++) {
    lv_obj_t *r = make_row(list, row_h);
    lv_obj_t *l = lv_label_create(r);
    lv_obj_set_style_text_font(l, F_NOTE, 0);
    lv_obj_set_style_text_color(l, C_TEXT, 0);
    lv_obj_set_size(l, 248, lv_font_get_line_height(F_NOTE));   /* one line: DOTS cuts */
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 16, 0);
    wifi_row_ssid[i] = l;
    sig_bars_make(r, LV_ALIGN_TOP_RIGHT, -16, (row_h - WIFI_SIGNAL_H) / 2, wifi_row_bar[i]);
    wifi_rows[i] = r;
    lv_obj_set_hidden(r, true);
    lv_obj_add_event_cb(r, wifi_net_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  make_bottom_bar(scr, 3);
}

/* ================= ROOM SENSOR SEARCH ================= */
static lv_obj_t *ble_scan_val;
static void configure_text_keyboard(lv_obj_t *kb, lv_obj_t *ta);
static lv_obj_t *ble_room_kb;
static lv_obj_t *ble_assign_sensor, *ble_assign_mac, *ble_room_ta, *ble_room_note;
static lv_obj_t *ble_rows[BLE_DISCOVERED_MAX], *ble_row_name[BLE_DISCOVERED_MAX],
                *ble_row_val[BLE_DISCOVERED_MAX];
static lv_obj_t *ble_row_bar[BLE_DISCOVERED_MAX][4];
static BleDiscovered ble_shown[BLE_DISCOVERED_MAX];
static int ble_shown_count = 0;
static uint8_t ble_chosen_mac[6];

static void ble_rescan_cb(lv_event_t *e) {
  (void)e;
  ble_request_scan();
  refresh_ui(true);
}
static void sensor_display_name(const BleDiscovered &sensor, char (&name)[BLE_SENSOR_NAME_SIZE]) {
  if (sensor.name[0]) {
    snprintf(name, sizeof(name), "%s", sensor.name);
  } else {
    snprintf(name, sizeof(name), "ATC_%02X%02X%02X",
             (unsigned)sensor.mac[3], (unsigned)sensor.mac[4], (unsigned)sensor.mac[5]);
  }
}
static void ble_assign_cb(lv_event_t *e) {
  (void)e;
  switch (ble_assign(ble_chosen_mac, lv_textarea_get_text(ble_room_ta))) {
    case BLE_ROOM_SAVED: go_back_to(SCR_SENSORS); break;
    case BLE_ROOM_EMPTY: set_text_if(ble_room_note, "Enter a room name"); break;
    case BLE_ROOM_FULL: set_text_if(ble_room_note, "Remove a saved sensor first"); break;
    case BLE_ROOM_SAVE_FAILED: set_text_if(ble_room_note, "Could not save room"); break;
  }
}
static void ble_row_cb(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i < 0 || i >= ble_shown_count) return;
  const BleDiscovered &sensor = ble_shown[i];
  memcpy(ble_chosen_mac, sensor.mac, sizeof(ble_chosen_mac));
  char name[BLE_SENSOR_NAME_SIZE], mac[18];
  sensor_display_name(sensor, name);
  ble_mac_format(ble_chosen_mac, mac, sizeof(mac));
  set_text_if(ble_assign_sensor, name);
  set_text_if(ble_assign_mac, mac);
  lv_keyboard_set_mode(ble_room_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_textarea_set_text(ble_room_ta, ble_room_name(ble_room_slot(ble_chosen_mac)));
  set_text_if(ble_room_note, "");
  go(SCR_BLEASSIGN);
}
static void build_blesens(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_BLESENS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Search sensors", true);
  lv_obj_t *list = make_list(scr);

  lv_obj_t *retry = make_row(list, STACK_INFO_H);
  stack_name(retry, "Scan again");
  ble_scan_val = stack_value(retry, "Searching...");
  lv_obj_add_event_cb(retry, ble_rescan_cb, LV_EVENT_CLICKED, nullptr);

  for (int i = 0; i < BLE_DISCOVERED_MAX; i++) {
    lv_obj_t *r = ble_rows[i] = make_row(list, STACK_INFO_H);
    ble_row_name[i] = stack_name(r, "");
    name_cap(ble_row_name[i], 248);
    ble_row_val[i] = stack_value(r, "");
    name_cap(ble_row_val[i], 248);
    sig_bars_make(r, LV_ALIGN_TOP_RIGHT, -16, (STACK_INFO_H - WIFI_SIGNAL_H) / 2, ble_row_bar[i]);
    set_hidden_if(r, true);
    lv_obj_add_event_cb(r, ble_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  make_bottom_bar(scr, 3);
}
/* ================= keypad screens (Wi-Fi password / ZIP) ====
 * Two sub-screens built on one pattern: a one-line textarea
 * and the LVGL keyboard under it, Cancel / confirm pills
 * between them. Dark styling on the project palette; the
 * keyboard's key labels ride LVGL's montserrat_20 (the one
 * font carrying the LV_SYMBOL_* key glyphs — see
 * style_keyboard). */
static void style_keypad_ta(lv_obj_t *ta) {
  lv_obj_set_style_bg_color(ta, lv_color_hex(PANEL_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(ta, 1, LV_PART_MAIN);
  lv_obj_set_style_border_color(ta, lv_color_hex(CARD_BD), LV_PART_MAIN);
  lv_obj_set_style_radius(ta, 10, LV_PART_MAIN);
  lv_obj_set_style_text_font(ta, F_BODY, LV_PART_MAIN);
  lv_obj_set_style_text_color(ta, C_TEXT, LV_PART_MAIN);
  lv_obj_set_style_pad_left(ta, 12, LV_PART_MAIN);
  lv_obj_set_style_pad_top(ta, 10, LV_PART_MAIN);
  lv_textarea_set_placeholder_text(ta, "");
}
static void style_keyboard(lv_obj_t *kb) {
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x000000), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(kb, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(kb, 6, LV_PART_MAIN);
  lv_obj_set_style_bg_color(kb, lv_color_hex(PANEL_BG), LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
  lv_obj_set_style_radius(kb, 8, LV_PART_ITEMS);
  lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
  /* The key labels use LVGL's montserrat_20, not a project
   * font: the keyboard's special keys are LV_SYMBOL_*
   * glyphs (backspace, enter, shift, arrows) and Nunito's
   * generated range does not contain them — they rendered
   * as tofu boxes in the host render. montserrat_20 is the
   * LVGL-native font that carries the symbol set; the
   * letters are close enough in weight to the project
   * fonts at key size. */
  lv_obj_set_style_text_font(kb, &lv_font_montserrat_20, LV_PART_ITEMS);
  lv_obj_set_style_text_color(kb, C_TEXT, LV_PART_ITEMS);
  /* modifier keys (CHECKED in the maps): one step lighter than
   * letters; without this the default theme paints them its own
   * pale grey */
  lv_obj_set_style_bg_color(kb, lv_color_hex(CARD_BD),
                            (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_CHECKED);
  lv_obj_set_style_text_color(kb, C_TEXT,
                              (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(kb, lv_color_hex(SEL_LIGHT),
                            (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_PRESSED);
  lv_obj_set_style_text_color(kb, lv_color_hex(ON_LIGHT),
                              (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_PRESSED);
}
static lv_obj_t *keypad_btn(lv_obj_t *scr, int x, int y, const char *txt, lv_event_cb_t cb) {
  lv_obj_t *b = mk_btn(scr);
  lv_obj_set_size(b, 136, 42); lv_obj_set_pos(b, x, y);
  style_pill(b, C_CYAN_HEX);
  Lctr(b, &font_18, C_TEXT, txt);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  return b;
}

static void ble_room_cancel_cb(lv_event_t *e) { (void)e; go_back(); }

static void build_bleassign(void) {
  lv_obj_t *scr = lv_obj_create(nullptr);
  g_scr[SCR_BLEASSIGN] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Room name", true);
  ble_assign_sensor = LctrW(scr, 16, 79, 288, F_BODY, C_TEXT, "");
  lv_label_set_long_mode(ble_assign_sensor, LV_LABEL_LONG_MODE_DOTS);
  ble_assign_mac = LctrW(scr, 16, 108, 288, F_VALUE, C_MUT, "");

  ble_room_ta = lv_textarea_create(scr);
  lv_obj_set_size(ble_room_ta, 288, 46);
  lv_obj_set_pos(ble_room_ta, 16, 140);
  lv_textarea_set_one_line(ble_room_ta, true);
  lv_textarea_set_max_length(ble_room_ta, BLE_ROOM_NAME_SIZE - 1);
  lv_textarea_set_placeholder_text(ble_room_ta, "Room name");
  style_keypad_ta(ble_room_ta);

  keypad_btn(scr, 16, 193, "Cancel", ble_room_cancel_cb);
  keypad_btn(scr, 168, 193, "Save", ble_assign_cb);
  ble_room_note = LctrW(scr, 16, 242, 288, F_VALUE, C_RED, "");

  lv_obj_t *kb = lv_keyboard_create(scr);
  lv_obj_set_size(kb, 320, 210);
  lv_obj_set_align(kb, LV_ALIGN_TOP_LEFT);
  lv_obj_set_pos(kb, 0, 270);
  ble_room_kb = kb;
  configure_text_keyboard(kb, ble_room_ta);
  lv_obj_add_event_cb(kb, ble_assign_cb, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(kb, ble_room_cancel_cb, LV_EVENT_CANCEL, nullptr);
}

/* ---- Wi-Fi password ---- */
static void pw_cancel_cb(lv_event_t *e) { (void)e; go_back(); }
static void pw_connect_cb(lv_event_t *e) {
  (void)e;
  net_request_connect(wifi_pw_target, lv_textarea_get_text(pw_ta));
  go_back_to(SCR_WIFI);   /* past the list: the Wi-Fi screen shows the outcome */
}
static void pw_kb_event(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_READY) pw_connect_cb(e);
  else if (lv_event_get_code(e) == LV_EVENT_CANCEL) pw_cancel_cb(e);
}

/* Phone-style password keyboard (owner, 2026-12-10: the stock
 * 12-column LVGL QWERTY gave ~22 px keys on this 320 px panel).
 * Ten letters per row, modifiers moved to their own row, so a
 * letter key is ~28x60 px with montserrat_24 labels and a
 * popover on press. Widths are in row units (20 per row);
 * hidden " " spacers give the a-row its half-key indent.
 * Four pages: lower, upper, digits+common symbols, rest of
 * printable ASCII — every character a WPA passphrase may
 * contain is reachable. The page keys (shift up/down arrows,
 * "abc", "123", "#+=") are handled in pw_kb_value_cb, which replaces LVGL's
 * default handler so those labels are never typed. */
#define KB_K   ((lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_POPOVER | 2))
#define KB_SP  ((lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_HIDDEN | 1))
#define KB_FN(w) ((lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_CHECKED | \
                  LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | (w)))
#define KB_BSW(w) ((lv_buttonmatrix_ctrl_t)(LV_BUTTONMATRIX_CTRL_CHECKED | (w)))   /* keeps auto-repeat */
#define KB_BS  KB_BSW(3)
static const char * const pw_map_lc[] = {
  "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
  " ", "a", "s", "d", "f", "g", "h", "j", "k", "l", " ", "\n",
  LV_SYMBOL_UP, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
  "123", " ", LV_SYMBOL_OK, ""
};
static const char * const pw_map_uc[] = {
  "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
  " ", "A", "S", "D", "F", "G", "H", "J", "K", "L", " ", "\n",
  LV_SYMBOL_DOWN, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
  "123", " ", LV_SYMBOL_OK, ""
};
static const lv_buttonmatrix_ctrl_t pw_ctrl_letters[] = {
  KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K,
  KB_SP, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_SP,
  KB_FN(3), KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_BS,
  KB_FN(4), (lv_buttonmatrix_ctrl_t)12, KB_FN(4)
};
static const char * const pw_map_num[] = {
  "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
  "-", "/", ":", ";", "(", ")", "$", "&", "@", "\"", "\n",
  "#+=", ".", ",", "?", "!", "'", "_", LV_SYMBOL_BACKSPACE, "\n",
  "abc", " ", LV_SYMBOL_OK, ""
};
static const char * const pw_map_sym[] = {
  "[", "]", "{", "}", "#", "%", "^", "*", "+", "=", "\n",
  "_", "\\", "|", "~", "<", ">", "`", "'", "\"", ",", "\n",
  "123", ".", "?", "!", "@", "&", "$", LV_SYMBOL_BACKSPACE, "\n",
  "abc", " ", LV_SYMBOL_OK, ""
};
static const lv_buttonmatrix_ctrl_t pw_ctrl_syms[] = {
  KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K,
  KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_K,
  /* 6 symbols (the dropped "*" / "-" live on the other page)
   * so "#+=" / "123" get 4 units and are not clipped */
  KB_FN(4), KB_K, KB_K, KB_K, KB_K, KB_K, KB_K, KB_BSW(4),
  KB_FN(4), (lv_buttonmatrix_ctrl_t)12, KB_FN(4)
};
static void pw_kb_value_cb(lv_event_t *e) {
  lv_obj_t *kb = (lv_obj_t *)lv_event_get_current_target(e);
  uint32_t id = lv_buttonmatrix_get_selected_button(kb);
  if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
  const char *t = lv_buttonmatrix_get_button_text(kb, id);
  if (!t) return;
  if (strcmp(t, LV_SYMBOL_UP) == 0) lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_UPPER);
  else if (strcmp(t, LV_SYMBOL_DOWN) == 0 || strcmp(t, "abc") == 0) lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  else if (strcmp(t, "123") == 0) lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_SPECIAL);
  else if (strcmp(t, "#+=") == 0) lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_2);
  else lv_keyboard_def_event_cb(e);   /* letters, space, backspace, OK -> READY */
}
static void configure_text_keyboard(lv_obj_t *kb, lv_obj_t *ta) {
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_LOWER, pw_map_lc, pw_ctrl_letters);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_TEXT_UPPER, pw_map_uc, pw_ctrl_letters);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_SPECIAL, pw_map_num, pw_ctrl_syms);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_2, pw_map_sym, pw_ctrl_syms);
  lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_keyboard_set_popovers(kb, true);
  lv_keyboard_set_textarea(kb, ta);
  /* our handler owns the page keys; the stock one would type
   * "ABC" / "123" / "#+=" into the field */
  lv_obj_remove_event_cb(kb, lv_keyboard_def_event_cb);
  lv_obj_add_event_cb(kb, pw_kb_value_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  style_keyboard(kb);
  lv_obj_set_style_pad_all(kb, 4, LV_PART_MAIN);
  lv_obj_set_style_pad_row(kb, 6, LV_PART_MAIN);
  lv_obj_set_style_pad_column(kb, 3, LV_PART_MAIN);
  lv_obj_set_style_text_font(kb, &lv_font_montserrat_24, LV_PART_ITEMS);
}
static lv_obj_t *pw_eye_lbl = nullptr;
static void pw_eye_cb(lv_event_t *e) {
  (void)e;
  bool hidden = !lv_textarea_get_password_mode(pw_ta);
  lv_textarea_set_password_mode(pw_ta, hidden);
  lv_label_set_text(pw_eye_lbl, hidden ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
}

void wifi_pw_open(const char *ssid) {
  snprintf(wifi_pw_target, sizeof(wifi_pw_target), "%s", ssid ? ssid : "");
  if (pw_ssid_lbl) lv_label_set_text(pw_ssid_lbl, wifi_pw_target);
  if (pw_ta) {
    lv_textarea_set_text(pw_ta, "");
    lv_textarea_set_password_mode(pw_ta, true);   /* every entry starts masked */
  }
  if (pw_eye_lbl) lv_label_set_text(pw_eye_lbl, LV_SYMBOL_EYE_OPEN);
  if (pw_kb) lv_keyboard_set_mode(pw_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
}
static void build_wifipw(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_WIFIPW] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Wi-Fi password", true);
  /* upper part: SSID 90, field 120..166, pills 182..224; the
   * keyboard sits on the bottom edge, 270..480 (keys ~46 px
   * tall: the 61 px keys of the first cut were too much grey
   * around the letters — owner, 2026-12-10) */
  pw_ssid_lbl = LctrW(scr, 16, 90, 288, F_BODY, C_TEXT, "");
  lv_label_set_long_mode(pw_ssid_lbl, LV_LABEL_LONG_MODE_CLIP);
  lv_obj_set_style_text_align(pw_ssid_lbl, LV_TEXT_ALIGN_CENTER, 0);
  pw_ta = lv_textarea_create(scr);
  lv_obj_set_size(pw_ta, 288, 46); lv_obj_set_pos(pw_ta, 16, 120);
  lv_textarea_set_one_line(pw_ta, true);
  lv_textarea_set_password_mode(pw_ta, true);
  lv_textarea_set_max_length(pw_ta, 63);
  style_keypad_ta(pw_ta);
  lv_obj_set_style_pad_right(pw_ta, 52, LV_PART_MAIN);   /* room for the eye */
  lv_textarea_set_placeholder_text(pw_ta, "Password");
  /* show/hide toggle over the field's right end (owner,
   * 2026-12-10); a sibling, not a child, so the textarea's
   * scrolling never moves it */
  lv_obj_t *eye = mk_btn(scr);
  lv_obj_set_size(eye, 48, 46); lv_obj_set_pos(eye, 256, 120);
  lv_obj_set_style_bg_opa(eye, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(eye, 0, 0);
  press_feedback(eye);
  pw_eye_lbl = Lctr(eye, &lv_font_montserrat_24, C_TEXT, LV_SYMBOL_EYE_OPEN);
  lv_obj_add_event_cb(eye, pw_eye_cb, LV_EVENT_CLICKED, nullptr);
  keypad_btn(scr, 16, 182, "Cancel", pw_cancel_cb);
  keypad_btn(scr, 168, 182, "Connect", pw_connect_cb);
  lv_obj_t *kb = lv_keyboard_create(scr);
  pw_kb = kb;
  lv_obj_set_size(kb, 320, 210);
  /* The keyboard constructor leaves LV_ALIGN_BOTTOM_MID on
   * the object, which turns a later set_pos() into an OFFSET
   * from the bottom edge — the keyboard landed at y=484,
   * fully off-screen (host-render catch, 2026-12-09). Pin
   * the align to TOP_LEFT first, then place it. */
  lv_obj_set_align(kb, LV_ALIGN_TOP_LEFT);
  lv_obj_set_pos(kb, 0, 270);
  configure_text_keyboard(kb, pw_ta);
  lv_obj_add_event_cb(kb, pw_kb_event, LV_EVENT_ALL, nullptr);
}

/* ---- weather ZIP ---- */
static void zip_cancel_cb(lv_event_t *e) { (void)e; go_back(); }
static void zip_save_cb(lv_event_t *e) {
  (void)e;
  const char *t = lv_textarea_get_text(zip_ta);
  if (strlen(t) != 5) return;   /* a US ZIP is 5 digits; stay put */
  net_set_zip(t);
  go_back();
}
static void zip_kb_event(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_READY) zip_save_cb(e);
  else if (lv_event_get_code(e) == LV_EVENT_CANCEL) zip_cancel_cb(e);
}
/* The ZIP pad's own key map (owner, 2026-12-09): the stock
 * NUMBER keyboard also carries a keyboard-mode key, +/-, "."
 * and cursor arrows — none of which a 5-digit ZIP can use.
 * This map has ONLY the digits, backspace and the check mark,
 * phone-pad style; the keyboard's built-in handler turns
 * LV_SYMBOL_BACKSPACE into a delete and LV_SYMBOL_OK into
 * LV_EVENT_READY, which zip_kb_event routes to the same save
 * as the Save pill. The Wi-Fi password keyboard has its own
 * phone-style maps (pw_map_*); this map is the ZIP screen's own. */
static const char * const zip_kb_map[] = {
  "1", "2", "3", "\n",
  "4", "5", "6", "\n",
  "7", "8", "9", "\n",
  LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, ""
};
static const lv_buttonmatrix_ctrl_t zip_kb_ctrl[] = {
  (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1,
  (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1,
  (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1,
  (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1, (lv_buttonmatrix_ctrl_t)1
};
static void build_zip(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_ZIP] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "ZIP code", true);
  LctrW(scr, 16, 84, 288, F_VALUE, C_MUT, "Weather for this ZIP code");
  zip_ta = lv_textarea_create(scr);
  lv_obj_set_size(zip_ta, 288, 48); lv_obj_set_pos(zip_ta, 16, 118);
  lv_textarea_set_one_line(zip_ta, true);
  lv_textarea_set_max_length(zip_ta, 5);
  lv_textarea_set_accepted_chars(zip_ta, "0123456789");
  lv_obj_set_style_text_align(zip_ta, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  style_keypad_ta(zip_ta);
  /* NO placeholder in the field (owner, 2026-12-09): the
   * keyboard focuses the textarea on entry, so the cursor is
   * already in the field — and the placeholder text drew
   * right over it. The field opens EMPTY with just the
   * blinking cursor; the caption above ("Weather for this
   * ZIP code") already says what the field is. style_keypad_ta
   * leaves the placeholder blank; nothing re-adds one here. */
  keypad_btn(scr, 16, 182, "Cancel", zip_cancel_cb);
  keypad_btn(scr, 168, 182, "Save", zip_save_cb);
  lv_obj_t *kb = lv_keyboard_create(scr);
  zip_kb = kb;
  lv_obj_set_size(kb, 320, 238);
  /* The keyboard constructor leaves LV_ALIGN_BOTTOM_MID on
   * the object, which turns a later set_pos() into an OFFSET
   * from the bottom edge — the keyboard landed at y=484,
   * fully off-screen (host-render catch, 2026-12-09). Pin
   * the align to TOP_LEFT first, then place it. */
  lv_obj_set_align(kb, LV_ALIGN_TOP_LEFT);
  lv_obj_set_pos(kb, 0, 242);
  lv_keyboard_set_textarea(kb, zip_ta);
  lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, zip_kb_map, zip_kb_ctrl);
  lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
  style_keyboard(kb);
  lv_obj_add_event_cb(kb, zip_kb_event, LV_EVENT_ALL, nullptr);
}

/* ================= SETTINGS ================= */
static void units_cb(lv_event_t *e) {
  /* segment halves: 0 = °F (left), 1 = °C (right). Display
   * only — stored pairs stay F-native (temp_units.h). */
  S.units_c = (int)(intptr_t)lv_event_get_user_data(e);
  refresh_ui(true);
}

lv_obj_t *g_settings_scroll_list = nullptr;
lv_obj_t *g_about_scroll_list = nullptr;

static void build_settings(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_SETTINGS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Settings", true);
  lv_obj_t *list = g_settings_scroll_list = make_list(scr);

  lv_obj_t *rb = make_row(list, STACK_INFO_H);
  stack_name(rb, "Brightness");
  set_val_bright = stack_value(rb, "Auto");
  row_chev(rb);
  lv_obj_add_event_cb(rb, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_BRIGHTNESS);

  lv_obj_t *tn = make_line_row(list, 54);
  name_cap(Llm(tn, 16, &font_body, C_TEXT, "Night mode"), 216);
  make_toggle(tn, 240, 5, &S.night_mode, TG_NIGHT, "On");

  lv_obj_t *ts = make_line_row(list, 54);
  name_cap(Llm(ts, 16, &font_body, C_TEXT, "Touch sounds"), 216);
  make_toggle(ts, 240, 5, &S.snd_touch, TG_SND, "Off");

  lv_obj_t *rv = make_row(list, STACK_INFO_H);
  stack_name(rv, "Volume");
  set_val_vol = stack_value(rv, "70%");
  row_chev(rv);
  lv_obj_add_event_cb(rv, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_VOLUME);

  menu_row1(list, "PIN", SCR_PIN_SETTINGS);

  lv_obj_t *un = make_line_row(list, 64);
  name_cap(Llm(un, 16, &font_body, C_TEXT, "Units"), 140);
  seg2_build(un, 176, 10, 128, "°F", "°C", units_cb, &units_seg);

  lv_obj_t *rt = make_row(list, STACK_INFO_H);
  stack_name(rt, "Time");
  set_val_time = stack_value(rt, "Auto · 12-hour");
  row_chev(rt);
  lv_obj_add_event_cb(rt, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_TIME);

  lv_obj_t *rw = make_row(list, STACK_INFO_H);
  stack_name(rw, "Wi-Fi");
  menu_val_wifi = stack_value(rw, "—");
  row_chev(rw);
  lv_obj_add_event_cb(rw, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_WIFI);

  menu_row1(list, "Statistics", SCR_STATS);
  menu_row1(list, "Voice", SCR_VOICE);
  menu_row1(list, "About", SCR_ABOUT);
  menu_row1(list, "Firmware update", SCR_UPDATE);
  menu_row1(list, "Factory reset", SCR_FACTORY_RESET);

  Lfootnote(list, "Touch sounds come alive with the speaker.");
  make_bottom_bar(scr, 3);
}

static lv_obj_t *reset_status, *reset_confirm, *reset_cancel;

static void factory_reset_cb(lv_event_t *) {
  if (lv_obj_has_state(reset_confirm, LV_STATE_DISABLED)) return;
  lv_obj_add_state(reset_confirm, LV_STATE_DISABLED);
  lv_obj_add_state(reset_cancel, LV_STATE_DISABLED);
  set_text_if(reset_status, "Resetting...");
  panel_request_factory_reset();
}

void factory_reset_failed(void) {
  set_text_if(reset_status, "Reset failed. Try again.");
  lv_obj_remove_state(reset_confirm, LV_STATE_DISABLED);
  lv_obj_remove_state(reset_cancel, LV_STATE_DISABLED);
}

static void build_factory_reset(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_FACTORY_RESET] = scr;
  style_screen_grad(scr);
  LctrW(scr, 0, 45, 320, F_TITLE, C_TEXT, "Factory reset");
  auto *summary = LctrW(scr, 24, 120, 272, &font_20, C_TEXT,
      "Erase the PIN, Wi-Fi, room sensors, ZIP code, time and thermostat settings. The panel will restart.");
  lv_label_set_long_mode(summary, LV_LABEL_LONG_WRAP);
  reset_status = LctrW(scr, 20, 287, 280, &font_18, C_MUT, "");
  reset_cancel = ghost_btn(scr, 16, 346, 136, 52);
  Lctr(reset_cancel, &font_20, C_TEXT, "Cancel");
  lv_obj_add_event_cb(reset_cancel, [](lv_event_t *) { go_back(); }, LV_EVENT_CLICKED, nullptr);
  reset_confirm = ghost_btn(scr, 168, 346, 136, 52);
  Lctr(reset_confirm, &font_20, C_RED, "Erase settings");
  lv_obj_add_event_cb(reset_confirm, factory_reset_cb, LV_EVENT_CLICKED, nullptr);
}


/* ================= TIME (2026-12-11) =================
 * Clock settings behind Settings -> Time. Source: Auto
 * (SNTP, timezone from the ZIP code) or Manual (set by
 * hand). Format: 12-hour with AM/PM, or 24-hour. The ZIP
 * row opens the SAME editor the Weather screen uses and
 * writes the SAME NVS key — one shared ZIP drives weather
 * and timezone (owner amendment, 2026-12-11); changing it
 * here re-runs the geocode cycle, which lands the new
 * timezone. The manual editor rows show only in Manual;
 * every step applies immediately. */
static void time_src_cb(lv_event_t *e) {
  /* segment halves: 0 = Auto (left), 1 = Manual (right) */
  S.time_auto = (int)(intptr_t)lv_event_get_user_data(e) == 0 ? 1 : 0;
  clock_set_source_auto(S.time_auto != 0);
  /* Switching to Manual with no valid clock starts the
   * editor from 12:00 instead of a dead "--:--". */
  if (!S.time_auto && !g_clock_valid) clock_apply_manual(12, 0);
  refresh_ui(true);
}
static void time_fmt_cb(lv_event_t *e) {
  /* segment halves: 0 = 12-hour (left), 1 = 24-hour (right) */
  S.time_12h = (int)(intptr_t)lv_event_get_user_data(e) == 0 ? 1 : 0;
  refresh_ui(true);
}
static void time_ampm_cb(lv_event_t *e) {
  (void)e;
  int h = 12, m = 0;
  if (g_clock_valid) {
    time_t t = clock_now();
    struct tm lt;
    if (localtime_r(&t, &lt)) { h = lt.tm_hour; m = lt.tm_min; }
  }
  clock_apply_manual(panel_clock::step_hour24(h, 12), m);
  refresh_ui(true);
}
static void build_time(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_TIME] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Time", true);
  lv_obj_t *list = make_list(scr);

  /* Layout (owner, 2026-12-11, after "manual does nothing"):
   * source and format are left/right segmented toggles, and
   * the manual editor sits DIRECTLY under the source toggle,
   * so tapping Manual puts Hour/Minute/AM-PM on screen at
   * once — no scroll hunt. In Auto the whole screen incl.
   * the footnote fits the 354 px list viewport. */
  lv_obj_t *cur = make_line_row(list, 48);
  name_cap(Llm(cur, 16, &font_body, C_TEXT, "Current time"), 216);
  tm_cur_val = Lrm(cur, -16, &font_body, C_CYAN, "--:--");

  lv_obj_t *srow = make_line_row(list, 58);
  name_cap(Llm(srow, 16, &font_body, C_TEXT, "Source"), 110);
  seg2_build(srow, 136, 7, 168, "Auto", "Manual", time_src_cb,
             &tm_src_seg, F_VALUE);

  /* manual editor: Hour / Minute steppers (Vacation row
   * geometry) plus an AM/PM row in 12-hour mode */
  struct Ed { const char *name; lv_obj_t **val; const char *init; int am, ap; };
  Ed eds[2] = {
    {"Hour", &tm_hour_val, "12", A_TMH_M, A_TMH_P},
    {"Minute", &tm_min_val, "00", A_TMM_M, A_TMM_P},
  };
  for (int i = 0; i < 2; i++) {
    lv_obj_t *r = make_line_row(list, 84);
    tm_edit_rows[i] = r;
    stack_name(r, eds[i].name);
    stepper_btns(r, 65, STACK_CTRL_Y, 40, &font_24, eds[i].am, eds[i].ap, 150);
    *eds[i].val = step_val(r, 105,
        STACK_CTRL_Y + (40 - lv_font_get_line_height(&font_24)) / 2,
        110, &font_24, eds[i].init);
  }
  lv_obj_t *ar = make_row(list, 54);
  tm_edit_rows[2] = ar;
  name_cap(Llm(ar, 16, &font_body, C_TEXT, "AM / PM"), 216);
  tm_ampm_val = Lrm(ar, -16, &font_body, C_CYAN, "PM");
  lv_obj_add_event_cb(ar, time_ampm_cb, LV_EVENT_CLICKED, nullptr);

  /* The one shared ZIP (weather + timezone): same editor
   * screen and same NVS key as the Weather screen's row. */
  lv_obj_t *zr = make_row(list, STACK_INFO_H);
  stack_name(zr, "ZIP code");
  tm_zip_val = stack_value(zr, "Not set");
  row_chev(zr);
  lv_obj_add_event_cb(zr, wx_zip_row_cb, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *frow = make_line_row(list, 58);
  name_cap(Llm(frow, 16, &font_body, C_TEXT, "Time format"), 124);
  seg2_build(frow, 146, 7, 158, "12-hour", "24-hour", time_fmt_cb,
             &tm_fmt_seg, F_VALUE);

  Lfootnote(list,
      "Auto: internet time; time zone from the ZIP above — the same ZIP as the weather. Manual ignores daylight saving and is lost when power is cut.");
  make_bottom_bar(scr, 3); /* General section: Settings child */
}

/* ================= ABOUT ================= */
static void build_about(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_ABOUT] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "About", true);
  lv_obj_t *list = g_about_scroll_list = make_list(scr);
  struct R { const char *name; lv_obj_t **val; const char *init; };
  R rs[9] = {
    {"Panel", nullptr, "LovyanGFX · panel 1.0"},
    {"Panel firmware", &about_ver, PANEL_FW_VERSION_TEXT},
    {"Ion thermostat", nullptr, "SYST0101CW · v4.79"},
    {"Furnace", nullptr, "Heil G80 · bus 0x44"},
    {"Outdoor unit", nullptr, "Heil HVA9 · bus 0x53"},
    {"Panel IP", &about_ip, "—"},
    {"Uptime", &about_up, "—"},
    {"Ion bus", nullptr, "not connected (bench)"},
    {"Data", nullptr, "are not sent anywhere"},
  };
  for (int i = 0; i < 9; i++) {
    lv_obj_t *r = lv_obj_create(list);
    lv_obj_set_width(r, lv_pct(100)); lv_obj_set_height(r, STACK_INFO_H); lv_obj_set_flex_grow(r, 0);
    style_rowbtn(r, DIVIDER);
    lv_obj_set_scrollable(r, false);
    stack_name(r, rs[i].name);
    lv_obj_t *v = stack_value(r, rs[i].init);
    if (rs[i].val) *rs[i].val = v;
  }
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= STATS ================= */
static void build_stats(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_STATS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Statistics", true);
  lv_obj_t *list = make_list(scr);
  struct R { const char *name; lv_obj_t **val; const char *init; };
  R rs[4] = {
    {"Heating", &st_heat, "0 min"},
    {"Cooling", &st_cool, "0 min"},
    {"Fan", &st_fan, "0 min"},
    {"Cycles", &st_cyc, "0"},
  };
  for (int i = 0; i < 4; i++) {
    lv_obj_t *r = make_line_row(list, STACK_INFO_H);
    stack_name(r, rs[i].name);
    *rs[i].val = stack_value(r, rs[i].init);
  }
  Lfootnote(list,
      "Bench counters: a call is counted from room temperature against the setpoints. Full statistics — stages, CFM, run hours — arrive when the panel joins the bus.");
  make_bottom_bar(scr, 3); /* General section: reached from the Main Menu page (or its Settings child) */
}

/* ================= PIN =================
 * Dots are drawn circles: Nunito has no U+25CB/U+25CF glyphs.
 *
 * One screen, four jobs (S.pin_mode): 0 unlock, 1 verify the
 * current code (change flow from Settings), 2 enter the new code,
 * 3 repeat the new code. The code itself lives in Preferences
 * as part of the lock setting (main.cpp). Enabling the lock
 * starts at "New PIN". Changing a PIN first verifies the old code.
 *
 * Brute-force guard (F-14): five consecutive failures — a wrong
 * unlock code, or a wrong "current" code in the change flow —
 * lock the keypad for 60 s; this screen shows the countdown.
 * A success resets the counter. Counter and lockout are RAM-only.
 * A confirmation mismatch is not a failure: it restarts the
 * change flow at "enter new" without touching the counter. */
static long pin_lock_seconds(void) {
  if (!S.pin_lock_until) return 0;
  int32_t rem_ms = (int32_t)(S.pin_lock_until - millis());
  if (rem_ms <= 0) { S.pin_lock_until = 0; return 0; }
  return (long)((rem_ms + 999) / 1000);
}
static void pin_fail(void) {
  S.pin_note = 1;
  S.pin_buf[0] = 0;
  S.pin_fails++;
  if (S.pin_fails >= 5) {
    S.pin_fails = 0;
    S.pin_lock_until = millis() + 60000;
    Serial.printf("[pin] 5 failed attempts — keypad locked for 60 s\n");
  }
}
static lv_obj_t *pin_change_row, *pin_settings_note;

static void open_pin_editor(int step) {
  set_text_if(pin_settings_note, "");
  S.pin_mode = step;
  S.pin_buf[0] = 0;
  S.pin_new[0] = 0;
  S.pin_note = 0;
  go(SCR_PIN);
}

static void pin_change_cb(lv_event_t *) {
  if (S.pin_enabled) open_pin_editor(1);
}

static void pin_toggle_cb(lv_event_t *) {
  if (S.pin_enabled) {
    set_text_if(pin_settings_note, pin_code_save("") ? "" : "Could not save PIN settings");
  } else {
    open_pin_editor(2);
  }
  refresh_ui(true);
}

static void build_pin_settings(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_PIN_SETTINGS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "PIN", true);
  lv_obj_t *list = make_list(scr);

  lv_obj_t *lock = make_line_row(list, 54);
  name_cap(Llm(lock, 16, &font_body, C_TEXT, "PIN lock"), 216);
  make_toggle(lock, 240, 5, &S.pin_enabled, TG_PIN, "Off", pin_toggle_cb);

  lv_obj_t *change = pin_change_row = make_row(list, 54);
  Llm(change, 16, &font_body, C_TEXT, "Change PIN");
  row_chev(change);
  lv_obj_add_event_cb(change, pin_change_cb, LV_EVENT_CLICKED, nullptr);

  Lfootnote(list, "Set a new PIN when enabling the lock. The panel asks for it after a minute of inactivity.");
  pin_settings_note = Lfootnote(list, "");
  make_bottom_bar(scr, 3);
}

static void pin_digit_cb(lv_event_t *e) {
  char d = (char)(intptr_t)lv_event_get_user_data(e);
  if (pin_lock_seconds() > 0) { refresh_ui(true); return; }
  if (d == 'C') {
    S.pin_buf[0] = 0;
    S.pin_note = 0;
  } else if (d == '<') {
    size_t n = strlen(S.pin_buf);
    if (n) S.pin_buf[n - 1] = 0;
    S.pin_note = 0;
  } else {
    S.pin_note = 0;
    size_t n = strlen(S.pin_buf);
    if (n < 4) { S.pin_buf[n] = d; S.pin_buf[n + 1] = 0; }
    if (strlen(S.pin_buf) == 4) {
      if (S.pin_mode == 0) {                    /* unlock */
        if (strcmp(S.pin_buf, g_pin_code) == 0) {
          S.pin_fails = 0;
          S.pin_buf[0] = 0;
          refresh_ui(true);
          go(SCR_MAIN);
          return;
        }
        pin_fail();
      } else if (S.pin_mode == 1) {             /* verify current */
        if (strcmp(S.pin_buf, g_pin_code) == 0) {
          S.pin_fails = 0;
          S.pin_buf[0] = 0;
          S.pin_mode = 2;
        } else {
          pin_fail();                           /* counts as a failed attempt */
        }
      } else if (S.pin_mode == 2) {             /* enter new */
        strcpy(S.pin_new, S.pin_buf);
        S.pin_buf[0] = 0;
        S.pin_mode = 3;
      } else {                                  /* repeat new */
        if (strcmp(S.pin_buf, S.pin_new) == 0) {
          if (!pin_code_save(S.pin_new)) {
            S.pin_buf[0] = 0;
            S.pin_note = 3;
            refresh_ui(true);
            return;
          }
          S.pin_new[0] = 0;
          S.pin_buf[0] = 0;
          S.pin_mode = 0;
          refresh_ui(true);
          go_back();   /* return to the PIN menu */
          return;
        }
        S.pin_note = 2;
        S.pin_new[0] = 0;
        S.pin_buf[0] = 0;
        S.pin_mode = 2;
      }
    }
  }
  refresh_ui(true);
}
static void pin_cancel_cb(lv_event_t *e) {
  (void)e;
  S.pin_buf[0] = 0;
  S.pin_note = 0;
  S.pin_new[0] = 0;
  if (S.pin_mode != 0) {           /* abort the change flow */
    S.pin_mode = 0;
    go_back();                     /* return to the PIN menu */
  } else {
    go_root(SCR_STANDBY);          /* unlock cancel: root exit, do not push PIN (B1 tail) */
  }
}
static void build_pin(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_PIN] = scr;
  style_screen_grad(scr);
  /* the Cancel pill owns the right zone (button x 228..312,
   * click area from x=220): the title is centered in the width
   * that remains and clips with an ellipsis rather than ever
   * running under Cancel (owner defect 2026-12-07: "Repeat new
   * PIN" collided with it — "PINancel"; same fixed-zone rule as
   * the name/value rows). Widest title is "Repeat new PIN". */
  /* x=1: the same +1 title shift as the shared headers
   * (font_title's ink runs 1 px left of its advance center —
   * see the header ink-alignment note at make_x_btn), applied
   * within this screen's own 216-wide zone */
  pin_title = LctrW(scr, 1, 16, 216, &font_title, C_TEXT, "Enter PIN");
  lv_label_set_long_mode(pin_title, LV_LABEL_LONG_DOT);
  lv_obj_t *cancel = mk_btn(scr);
  lv_obj_set_size(cancel, 84, 40); lv_obj_set_pos(cancel, 228, 12);
  lv_obj_set_ext_click_area(cancel, 8);
  lv_obj_set_style_bg_opa(cancel, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(cancel, 0, 0);
  lv_obj_set_style_radius(cancel, 0, 0);
  Lctr(cancel, &font_18, C_MUT, "Cancel");
  lv_obj_add_event_cb(cancel, pin_cancel_cb, LV_EVENT_CLICKED, nullptr);
  for (int i = 0; i < 4; i++) {
    lv_obj_t *dot = lv_obj_create(scr);
    lv_obj_set_size(dot, 14, 14);
    lv_obj_set_pos(dot, 111 + i * 32, 66);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(dot, 2, 0);
    lv_obj_set_style_border_color(dot, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_all(dot, 0, 0);
    lv_obj_set_scrollable(dot, false);
    pin_dots_c[i] = dot;
  }
  pin_msg = LctrW(scr, 0, 96, 320, &font_18, C_RED, "Wrong PIN");
  lv_obj_set_hidden(pin_msg, true);
  static const char keys[12] = {'1','2','3','4','5','6','7','8','9','C','0','<'};
  for (int i = 0; i < 12; i++) {
    int cx = 34 + (i % 3) * 88;
    int cy = 128 + (i / 3) * 68;
    lv_obj_t *b = mk_btn(scr);
    lv_obj_set_size(b, 76, 56); lv_obj_set_pos(b, cx, cy);
    lv_obj_set_style_radius(b, 24, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(PANEL_BG), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(TOG_BD), 0);
    char s[2] = {keys[i], 0};
    Lctr(b, &font_24, C_TEXT, s);
    lv_obj_add_event_cb(b, pin_digit_cb, LV_EVENT_CLICKED, (void *)(intptr_t)keys[i]);
  }
}

/* ================= VOICE (stub, as the YAML) ================= */
static void build_voice(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_VOICE] = scr;
  style_screen_grad(scr);
  make_title_header(scr, "Voice");
  lv_obj_t *circ = lv_obj_create(scr);
  lv_obj_set_size(circ, 96, 96); lv_obj_set_pos(circ, 112, 104);
  lv_obj_set_style_bg_opa(circ, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(circ, 3, 0);
  lv_obj_set_style_border_color(circ, C_CYAN, 0);
  lv_obj_set_style_radius(circ, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_all(circ, 0, 0);
  lv_obj_set_scrollable(circ, false);
  Lctr(circ, &font_mic_big, C_CYAN, "\uE31D");
  LctrW(scr, 0, 224, 320, &font_b24, C_TEXT, "Voice assistant");
  Lnote_ctr(scr, 30, 262, 260,
      g_mic_connected
          ? "The SPH0645 microphone is connected."
          : "The SPH0645 microphone and speaker are not connected yet. The screen comes alive at the voice stage.");

  /* No volume control here anymore (owner, 2026-12-09): the
   * slider this screen carried for a few hours (PR #16) moved
   * to Settings -> Volume when the owner consolidated all
   * sound into the one master volume there. This screen is
   * about the microphone and the assistant only. */

  make_bottom_bar(scr, 2);
}

/* ================= STARTUP AND FIRMWARE UPDATE ================= */
struct ProgressView {
  lv_obj_t *screen;
  lv_obj_t *stage;
  lv_obj_t *bar;
  lv_obj_t *percent;
};
static ProgressView startup_view{};
static ProgressView update_view{};
static lv_obj_t *update_address, *update_password;

static ProgressView build_progress_view(const char *title) {
  ProgressView view{};
  view.screen = lv_obj_create(nullptr);
  style_screen_grad(view.screen);
  LctrW(view.screen, 12, 142, 296, F_TITLE, C_TEXT, title);
  view.stage = LctrW(view.screen, 12, 192, 296, F_VALUE, C_MUT, "");
  view.bar = lv_bar_create(view.screen);
  lv_obj_set_size(view.bar, 240, 8);
  lv_obj_set_pos(view.bar, 40, 236);
  lv_obj_set_style_bg_color(view.bar, lv_color_hex(CARD_BD), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(view.bar, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(view.bar, C_CYAN, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(view.bar, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_bar_set_range(view.bar, 0, 100);
  view.percent = LctrW(view.screen, 0, 260, 320, F_VALUE, C_TEXT, "0%");
  return view;
}

static void set_progress(const ProgressView &view, int percent, const char *stage) {
  set_text_if(view.stage, stage);
  set_hidden_if(view.bar, percent < 0);
  set_hidden_if(view.percent, percent < 0);
  if (percent < 0) return;
  if (percent > 100) percent = 100;
  if (lv_bar_get_value(view.bar) != percent)
    lv_bar_set_value(view.bar, percent, LV_ANIM_OFF);
  char text[8];
  snprintf(text, sizeof(text), "%d%%", percent);
  set_text_if(view.percent, text);
}

void startup_screen_show(bool new_firmware) {
  startup_view = build_progress_view(new_firmware ? "Finishing update" : "Starting panel");
  lv_screen_load(startup_view.screen);
}

void startup_screen_progress(int percent, const char *stage) {
  set_progress(startup_view, percent, stage);
  lv_refr_now(nullptr);
}

void startup_screen_remove(void) {
  lv_obj_delete(startup_view.screen);
  startup_view = {};
}

static void build_update_screen(void) {
  update_view = build_progress_view("Firmware update");
  g_scr[SCR_UPDATE] = update_view.screen;
  make_back_btn(update_view.screen, 5);
  update_address = LctrW(update_view.screen, 12, 324, 296, F_BODY, C_TEXT, "");
  update_password = LctrW(update_view.screen, 12, 365, 296, F_VALUE, C_MUT, "");
  set_progress(update_view, -1, "Checking Wi-Fi...");
}

void update_screen_session(const char *address, const char *password) {
  set_text_if(update_address, address);
  set_text_if(update_password, password);
}

void update_screen_progress(int percent, const char *stage, bool draw_now) {
  set_progress(update_view, percent, stage);
  if (draw_now) lv_refr_now(nullptr);
}

bool build_all_screens(bool show_progress) {
  /* Boot checkpoints (2026-12-04 boot-loop hunt): one Serial line
   * per screen with the free heap after it, so a panic or an
   * allocation failure names the exact screen from a single log.
   * A builder that fails to produce its screen is FATAL-logged
   * and stops the build instead of crashing later on a NULL. */
  struct Step { int idx; void (*fn)(void); };
  static const Step steps[] = {
    {SCR_MAIN, build_main},         {SCR_STANDBY, build_standby},
    {SCR_ADJUST, build_adjust},     {SCR_MENU, build_menu},
    {SCR_SYSTEM, build_system},     {SCR_FAN, build_fan},
    {SCR_SCHEDULE, build_schedule},
    {SCR_PROFEDIT, build_profedit}, {SCR_COMFORT, build_comfort},
    {SCR_SENSORS, build_sensors},   {SCR_VACATION, build_vacation},
    {SCR_REMINDERS, build_reminders}, {SCR_WEATHER, build_weather},
    {SCR_BRIGHTNESS, build_brightness}, {SCR_VOLUME, build_volume},
    {SCR_WIFI, build_wifi},         {SCR_SETTINGS, build_settings},
    {SCR_ABOUT, build_about},       {SCR_STATS, build_stats},
    {SCR_PIN, build_pin},           {SCR_VOICE, build_voice},
    {SCR_PIN_SETTINGS, build_pin_settings},
    {SCR_WIFIPW, build_wifipw},     {SCR_ZIP, build_zip},
    {SCR_WIFINETS, build_wifinets}, {SCR_TIME, build_time},
    {SCR_BLESENS, build_blesens},   {SCR_BLEASSIGN, build_bleassign},
    {SCR_UPDATE, build_update_screen},
    {SCR_FACTORY_RESET, build_factory_reset},
  };
  constexpr unsigned count = sizeof(steps) / sizeof(steps[0]);
  for (unsigned i = 0; i < count; i++) {
    steps[i].fn();
    if (!g_scr[steps[i].idx] || lv_obj_get_child_count(g_scr[steps[i].idx]) == 0) {
      Serial.printf("[panel-fw][FATAL] screen %s failed to build (allocation? / no children)\n",
                    kScrName[steps[i].idx]);
      return false;
    }
    Serial.printf("[panel-fw][cp] built %-10s heap %u\n",
                  kScrName[steps[i].idx], (unsigned)ESP.getFreeHeap());
    if (show_progress && (i + 1) % 5 == 0)
      startup_screen_progress(60 + 35 * (i + 1) / count, "Preparing screens");
  }
  return true;
}

/* ============ animated setpoint numbers ============
 * Setpoint changes glide instead of jumping: the adjust screen
 * counts its big number to the new value over 250 ms. */
static void num_exec(void *var, int32_t v) {
  NumAnim *n = (NumAnim *)var;
  *n->disp = (int)v;
  char b[16];
  fmt_sp_bare(b, sizeof(b), (int)v);
  lv_label_set_text(n->label, b);
}
static void num_show(NumAnim *n, int target, bool snap) {
  if (!n->label) return;
  if (snap || *n->disp == -999 || *n->disp == target) {
    lv_anim_delete(n, num_exec);
    *n->disp = target;
    char b[16];
    fmt_sp_bare(b, sizeof(b), target);
    lv_label_set_text(n->label, b);
    return;
  }
  lv_anim_delete(n, num_exec);
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, n);
  lv_anim_set_exec_cb(&a, num_exec);
  lv_anim_set_values(&a, *n->disp, target);
  lv_anim_set_duration(&a, 250);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_start(&a);
}

/* ================= the DISPLAYED profile (owner rules,
 * 2026-12-09) =================
 * The active comfort profile is derived from the mode and live
 * setpoints, not persisted as a separate selection. In order:
 *   (vacation on -> "Vacation"; the call sites keep that
 *    short-circuit, as before — it is not part of this value)
 *   mode is not Auto (Heat / Cool / Off)        -> Manual
 *   Auto, and the live pair equals a stored profile pair,
 *     first match in Home, Away, Sleep, Day, Evening, Night
 *     order                                     -> that profile
 *   Auto, no pair matches                       -> Manual
 * Returns an index into prof_names[7] (3 = Manual). */
static int derived_profile(void) {
  if (S.ui_mode != 3) return 3;
  if (S.heat_sp == S.home_h && S.cool_sp == S.home_c) return 0;
  if (S.heat_sp == S.away_h && S.cool_sp == S.away_c) return 1;
  if (S.heat_sp == S.sleep_h && S.cool_sp == S.sleep_c) return 2;
  if (S.heat_sp == S.day_h && S.cool_sp == S.day_c) return 4;
  if (S.heat_sp == S.eve_h && S.cool_sp == S.eve_c) return 5;
  if (S.heat_sp == S.night_h && S.cool_sp == S.night_c) return 6;
  return 3;
}

/* ================= refresh_ui (port of the YAML script) =================
 * Same structure as the ESPHome script: a signature gate skips the
 * run when the active page and every input are unchanged (label
 * writes invalidate and would steal frames from scrolling), then
 * only the section for the active page executes. */
void refresh_ui(bool force) {
  char buf[256];
  float rtc = g_temp_c;
  bool sht_ok = isfinite(rtc) && rtc > -40.0f;
  float rtf = sht_ok ? rtc * 9.0f / 5.0f + 32.0f : 0.0f;
  panel_reference::Readings readings;
  if (sht_ok) readings.wall = rtc;
  const uint32_t sample_time = millis();
  for (int slot = 0; slot < BLE_SLOT_COUNT; ++slot) {
    if (!ble_slot_has(slot)) continue;
    readings.names[slot] = ble_room_name(slot);
    ble_slot_temp_c(slot, &readings.rooms[slot], sample_time);
  }
  const auto ambient = readings.display(S.ref_source);
  const bool ambient_ok = isfinite(ambient.temperature);
  char display_temp[8] = "--";
  if (ambient_ok)
    panel_temp::format_measured_c(display_temp, sizeof(display_temp),
                                  ambient.temperature, units_c(), 0, false);
  float hum = g_hum;
  bool hum_ok = !isnan(hum);
  float luxv = g_lux;
  bool tsl_ok = g_tsl_ok && !isnan(luxv);
  int m = S.ui_mode;
  int eh = eff_heat();
  int ec = eff_cool();
  /* the profile every display below names/marks (derived,
   * never the stored selection — see derived_profile()) */
  int dprof = derived_profile();
  /* Running state from demand (F3): the same formula and
   * thresholds counters_tick() in main.cpp accrues the bench
   * statistics on — Heat/Auto demand heat below eh - 0.3 F,
   * Cool/Auto demand cool above ec + 0.3 F. PanelState stores
   * only the combined prev_call, and only at the counters'
   * 60 s cadence, so refresh derives the split here at its own
   * 1 s cadence from the same inputs. -1 = sensor out
   * (unknown), 0 idle, 1 heating, 2 cooling. Fan running is a
   * call or a continuous fan setting — the same condition
   * stat_fan_min accrues on. */
  int run_state = -1;
  if (sht_ok) {
    bool heat_call = (m == 1 || m == 3) && rtf < eh - 0.3f;
    bool cool_call = (m == 2 || m == 3) && rtf > ec + 0.3f;
    run_state = heat_call ? 1 : (cool_call ? 2 : 0);
  }
  bool fan_running = (run_state > 0) || (S.fan_mode != 0);
  static const char *mode_en[4] = {"Off", "Heat", "Cool", "Auto"};
  static const char *mode_sb[4] = {"Off", "Heating", "Cooling", "Auto"};
  static const char *prof_names[7] = {"Home", "Away", "Sleep", "Manual", "Day", "Evening", "Night"};
  lv_obj_t *act = lv_screen_active();

  /* Wall clock (2026-12-11): valid only when net.cpp says so
   * (SNTP synced + ZIP timezone known, or set by hand). The
   * minute term in the signature below is what moves the
   * standby clock once a minute on the 1 Hz refresh; the
   * guarded label writes keep every other pass redraw-free. */
  bool clk_ok = g_clock_valid;
  int clk_h = 0, clk_m = 0;
  if (clk_ok) {
    time_t t = clock_now();
    struct tm lt;
    if (localtime_r(&t, &lt)) { clk_h = lt.tm_hour; clk_m = lt.tm_min; }
    else clk_ok = false;
  }

  {
    static lv_obj_t *g_page = nullptr;
    static unsigned long g_sig = 0;
    static int g_age = 1000;
    unsigned long sig = 0;
    auto mix = [&sig](long v) { sig = sig * 131UL + (unsigned long)v; };
    /* A1: the signature is built from DISPLAYED (rounded)
     * values — whole degrees F, whole percent, whole lux — not
     * the raw sensor floats. The old tenths-of-a-degree term
     * let SHT40 noise (±0.1 F) change the signature several
     * times a minute while nothing on screen moved, and every
     * change ran the full refresh. An absent sensor contributes
     * a fixed sentinel, never its raw value: (long)(NaN) is
     * undefined behavior and would make the signature unstable
     * (review F-01). */
    mix(sht_ok ? (long)lroundf(units_c() ? rtc * 10.0f : rtf) : -1L);
    mix((hum_ok && isfinite(hum)) ? (long)lroundf(hum) : -1L);
    mix((tsl_ok && isfinite(luxv)) ? (long)lroundf(luxv) : -1L);
    mix(m); mix(eh); mix(ec); mix(S.fan_mode); mix(S.circ_min);
    mix(run_state + 1); mix(fan_running ? 1 : 0);
    mix(S.profiles_on); mix(S.vac_on);
    mix(S.vac_days); mix(S.vac_h); mix(S.vac_c);
    mix(S.home_h); mix(S.home_c); mix(S.away_h); mix(S.away_c);
    mix(S.sleep_h); mix(S.sleep_c);
    mix(S.day_h); mix(S.day_c); mix(S.eve_h); mix(S.eve_c);
    mix(S.night_h); mix(S.night_c);
    mix(S.ref_source); mix(S.prof_edit);
    mix((long)S.filter_hours); mix(S.wd_noheat); mix(S.wd_long);
    mix(S.alert_low); mix(S.alert_hum);
    mix(S.bright_auto); mix((long)(S.bright_man * 100.0f + 0.5f)); mix(S.night_mode);
    mix(S.snd_touch); mix(S.pin_enabled); mix(S.vol_pct);
    mix(S.stat_heat_min); mix(S.stat_cool_min); mix(S.stat_fan_min); mix(S.stat_cycles);
    mix((long)strlen(S.pin_buf)); mix(S.pin_note); mix(S.pin_mode);
    mix(pin_lock_seconds());   /* countdown ticks the PIN screen every second */
    mix(sht_ok ? 1 : 0); mix(hum_ok ? 1 : 0); mix(tsl_ok ? 1 : 0);
    mix((long)(g_uptime_s / 60));
    mix(clk_ok ? 1 : 0); mix(clk_h * 60 + clk_m);
    mix(S.time_auto); mix(S.time_12h); mix(S.units_c);
    /* Wi-Fi / weather (2026-12-09): net.cpp mutates its
     * globals asynchronously (a scan lands, a connect
     * completes, a fetch returns), so they belong in the
     * signature — otherwise the gate would sit on stale
     * labels until the 30 s age cap. Strings fold in as a
     * cheap character hash. */
    /* unsigned folding: the old signed `long h = h*33 + c`
     * overflowed on long strings (UB) */
    { auto mix_str = [&sig](const char *p) {
        for (; *p; p++) sig = sig * 33UL + (unsigned char)*p;
        sig = sig * 131UL + 1UL;   /* terminator: "ab"+"c" != "a"+"bc" */
      };
      mix_str(display_temp);
      if (act == g_scr[SCR_MAIN]) mix_str(ambient.room_name);
      if (act == g_scr[SCR_STANDBY] && ambient_ok && units_c())
        mix((long)lroundf(ambient.temperature * 10.0f));
      if (act == g_scr[SCR_WIFI] || act == g_scr[SCR_WIFINETS] ||
          act == g_scr[SCR_ABOUT] || act == g_scr[SCR_MENU]) {
        mix(g_wifi_connected);
        mix_str(g_wifi_ssid);
      }
      if (act == g_scr[SCR_WIFI]) {
        mix(signal_level(g_wifi_rssi));
        mix_str(g_wifi_err);
      }
      if (act == g_scr[SCR_WIFI] || act == g_scr[SCR_ABOUT]) mix_str(g_wifi_ip);
      if (act == g_scr[SCR_WIFINETS]) {
        mix(g_wifi_state);
        mix(g_scan_gen);
        mix(g_scan_failed);
      }
      if (act == g_scr[SCR_SENSORS] || act == g_scr[SCR_BLESENS]) {
        mix((long)g_ble_gen);
        mix(ble_scanning());
        for (int s = 0; s < BLE_SLOT_COUNT; s++) {
          const float tc = readings.rooms[s];
          mix(isfinite(tc) ? (long)lroundf(tc * 10.0f) : -9999L);
        }
      }
      if (act == g_scr[SCR_TIME]) mix_str(g_wx_zip);
      mix_str(g_wx_zip); mix_str(g_wx.place); }
    mix(g_wx.has ? 1 : 0);
    mix((long)lroundf(units_c() ? (g_wx.temp_f - 32.0f) * 10.0f / 9.0f
                                : g_wx.temp_f));
    mix(g_wx.code); mix(g_wx.hi_f); mix(g_wx.lo_f);
    g_age++;
    if (!force && act == g_page && sig == g_sig && g_age < 30) return;
    g_page = act; g_sig = sig; g_age = 0;
  }

  /* ---------- hub bar temperature circles (every hub page) ---------- */
  {
    /* B4: every bar label shows the SAME string, so they all
     * point at one persistent buffer via set_text_static — the
     * 1 Hz temperature path never reallocates a label buffer. */
    static char bar_buf[8] = "";
    if (strcmp(display_temp, bar_buf) != 0) {
      snprintf(bar_buf, sizeof(bar_buf), "%s", display_temp);
      for (int i = 0; i < bar_temp_count; i++)
        lv_label_set_text_static(bar_temp_lbls[i], bar_buf);
    }
  }

  /* ---------- hub bar running-state colors (F3) ----------
   * Slot 0's ring + label and slot 1's fan follow what is
   * actually running, not the selected mode: heating C_HEAT,
   * cooling C_COOL, idle muted; the fan is bright while it
   * runs, muted while it does not. A bar built active for its
   * own page (filled light disc in slot 0 or 1) keeps its
   * build colors — the page-active presentation wins there. */
  {
    lv_color_t run_col = (run_state == 1) ? C_HEAT : (run_state == 2) ? C_COOL : C_MUT;
    lv_color_t fan_col = fan_running ? C_TEXT : C_MUT;
    for (int i = 0; i < bar_reg_count; i++) {
      if (bar_page_active[i] != 0 && bar_ring_objs[i]) {
        set_border_color_if(bar_ring_objs[i], run_col, LV_PART_MAIN);
        set_text_color_if(bar_temp_lbls[i], run_col, LV_PART_MAIN);
      }
      if (bar_page_active[i] != 1 && bar_fan_lbls[i]) {
        set_text_color_if(bar_fan_lbls[i], fan_col, LV_PART_MAIN);
      }
    }
  }

  if (act == g_scr[SCR_MAIN] || act == g_scr[SCR_STANDBY]) {
    /* ---------- MAIN (ecobee frame: mode pill, humidity, big number) ---------- */
    set_text_if(lbl_mode_pill, mode_en[m]);   /* pill size is fixed at build; only the word changes */
    { /* pill colors follow the mode (owner spec 2026-12-07):
       * Heat = heat orange, Cool = bright cool blue (C_COOL,
       * the cool-state color — not the darker chrome accent),
       * Off = white, border and text alike. Auto keeps white
       * text and the two-tone outline built into the pill (left
       * half C_COOL, right half orange); the native border
       * steps aside (width 0) while the halves are shown. */
      lv_color_t pc = (m == 1) ? C_HEAT : (m == 2) ? C_COOL : C_TEXT;
      bool auto_mode = (m == 3);
      set_border_width_if(mode_pill_btn, auto_mode ? 0 : 2, LV_PART_MAIN);
      if (!auto_mode) set_border_color_if(mode_pill_btn, pc, LV_PART_MAIN);
      set_text_color_if(lbl_mode_pill, pc, LV_PART_MAIN);
      set_hidden_if(mode_pill_half_l, !auto_mode);
      set_hidden_if(mode_pill_half_r, !auto_mode);
    }
    if (hum_ok) snprintf(buf, sizeof(buf), "%.0f%%", hum);
    else snprintf(buf, sizeof(buf), "--%%");
    set_text_if(lbl_hum, buf);
    /* outdoor temperature under the weather slot (net.cpp's
     * Open-Meteo data; "--" until the first fetch) */
    if (g_wx.has) fmt_meas_f(buf, sizeof(buf), (double)g_wx.temp_f, 0);
    else snprintf(buf, sizeof(buf), "--");
    set_text_if(lbl_main_wx, buf);
    set_text_if(lbl_main_prof, S.vac_on ? "Vacation" : prof_names[dprof]);
    set_hidden_if(lbl_main_prof, m == 0 && !S.vac_on);
    set_text_if(lbl_main_room, ambient.room_name);
    set_hidden_if(lbl_main_room, !ambient.room_name[0]);
    {
      static char big_buf[8] = "";
      if (strcmp(display_temp, big_buf) != 0) {
        snprintf(big_buf, sizeof(big_buf), "%s", display_temp);
        lv_label_set_text_static(lbl_big, big_buf);
        lv_label_set_text_static(sb_big, big_buf);
      }
    }
    {
      /* setpoint pill: hidden in Off; mode accent otherwise */
      if (m == 0) {
        set_hidden_if(sp_pill, true);
      } else {
        set_hidden_if(sp_pill, false);
        lv_color_t acc = (m == 1) ? C_HEAT : (m == 2) ? C_COOL : C_TEXT;
        set_border_color_if(sp_pill, acc, LV_PART_MAIN);
        set_text_color_if(sp_val, acc, LV_PART_MAIN);
        /* the icon shows what is RUNNING, not the selected mode
         * (UI report 03 section 4: the mode is the word and the
         * pill border; the icon follows the actual call — flame
         * while heating, snowflake while cooling, and the
         * thermostat glyph F076 in the idle value tone while
         * neither runs, which is also where F076 gets its only
         * placement). run_state is the panel's own demand
         * estimate computed above; with no sensor it is -1 and
         * the pill reads idle. */
        set_hidden_if(sp_icon, false);
        if (run_state == 1) {
          set_text_color_if(sp_icon, C_HEAT, LV_PART_MAIN);
          set_text_if(sp_icon, "\uEF55");
        } else if (run_state == 2) {
          set_text_color_if(sp_icon, C_COOL, LV_PART_MAIN);
          set_text_if(sp_icon, "\uEB3B");
        } else {
          set_text_color_if(sp_icon, C_MUT, LV_PART_MAIN);
          set_text_if(sp_icon, "\uF076");
        }
        if (m == 1) {
          fmt_sp_bare(buf, sizeof(buf), eh);
        } else if (m == 2) {
          fmt_sp_bare(buf, sizeof(buf), ec);
        } else {
          char hb[16], cb[16];
          fmt_sp_bare(hb, sizeof(hb), eh);
          fmt_sp_bare(cb, sizeof(cb), ec);
          snprintf(buf, sizeof(buf), "%s–%s", hb, cb);
        }
        /* No re-align here: the +12 icon offset is the label's
         * stored alignment since the A1 pass (asserted once at
         * build), and LVGL reapplies a stored alignment when the
         * text changes. The old code re-aligned every refresh. */
        set_text_if(sp_val, buf);
      }
      static const int mvals[4] = {1, 2, 3, 0}; /* rows: Heat Cool Auto Off */
      picker_mark(&pk_main_mode, mvals, m);
    }
  }
  if (act == g_scr[SCR_STANDBY]) {
    /* ---------- STANDBY (real clock since 2026-12-11) ---------- */
    if (ambient_ok) {
      char tb[16];
      panel_temp::format_measured_c(tb, sizeof(tb), ambient.temperature, units_c(),
                                    units_c() ? 1 : 0, false);
      snprintf(buf, sizeof(buf), "%s · %s", mode_sb[m], tb);
    }
    else snprintf(buf, sizeof(buf), "%s", mode_sb[m]);
    set_text_if(sb_mode, buf);
    panel_clock::ClockText ct;
    bool have = clk_ok && panel_clock::format(clk_h, clk_m, S.time_12h != 0, ct);
    static char last_hm[6] = "";
    static char last_ampm[3] = "";
    const char *hm = have ? ct.hm : "--:--";
    const char *ampm = have ? ct.ampm : "";
    if (strcmp(hm, last_hm) != 0 || strcmp(ampm, last_ampm) != 0) {
      snprintf(last_hm, sizeof(last_hm), "%s", hm);
      snprintf(last_ampm, sizeof(last_ampm), "%s", ampm);
      set_text_if(sb_time, hm);
      set_text_if(sb_ampm, ampm);
      if (ampm[0]) {
        /* 12-hour: digits + AM/PM center as one group, the
         * AM/PM baseline riding the digits' baseline. */
        lv_point_t dsz, asz;
        lv_text_get_size(&dsz, hm, F_SET, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_text_get_size(&asz, ampm, &font_m20, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const int gap = 8;
        int x = (320 - (dsz.x + gap + asz.x)) / 2;
        lv_obj_set_width(sb_time, dsz.x);
        lv_obj_set_pos(sb_time, x, 338);
        lv_obj_set_pos(sb_ampm, x + dsz.x + gap,
                       338 + lv_font_get_line_height(F_SET) -
                           lv_font_get_line_height(&font_m20) - 2);
        set_hidden_if(sb_ampm, false);
      } else {
        lv_obj_set_width(sb_time, 320);
        lv_obj_set_pos(sb_time, 0, 338);
        set_hidden_if(sb_ampm, true);
      }
    }
  }
  if (act == g_scr[SCR_ADJUST]) {
    /* ---------- ADJUST ---------- */
    static int last_adj_m = -1;
    bool snap = (m != last_adj_m);
    last_adj_m = m;
    if (m == 3) {
      set_hidden_if(adj_single, true);
      set_hidden_if(adj_dual, false);
      num_show(&na_h, eh, snap);
      num_show(&na_c, ec, snap);
    } else {
      set_hidden_if(adj_single, false);
      set_hidden_if(adj_dual, true);
      /* Celsius single value ("21.5") is four glyphs: at
       * font_120 it would run under the stepper rings, so it
       * drops to the bold display face F_SET, recentered on
       * the block axis (y=89). Fahrenheit keeps font_120. */
      {
        const lv_font_t *vf = units_c() ? F_SET : &font_120;
        if (lv_obj_get_style_text_font(adj_val, LV_PART_MAIN) != vf) {
          lv_obj_set_style_text_font(adj_val, vf, 0);
          lv_obj_set_y(adj_val, 89 - lv_font_get_line_height(vf) / 2);
        }
      }
      num_show(&na_val, (m == 2) ? ec : eh, snap);
      lv_color_t acc = (m == 2) ? C_COOL : C_HEAT;
      set_border_color_if(adj_m_btn, acc, LV_PART_MAIN);
      set_border_color_if(adj_p_btn, acc, LV_PART_MAIN);
    }
    set_text_if(adj_note, S.vac_on ? "Vacation setpoint" : "Hold until I change it manually");
    /* the note stays attached under the visible block, at the
     * gap it had before the 2026-12-09 centering moved both
     * blocks down (single 383, dual 365) */
    { int ny = (m == 3) ? 365 : 383;
      if (lv_obj_get_y(adj_note) != ny) lv_obj_set_y(adj_note, ny); }
  }
  if (act == g_scr[SCR_SYSTEM]) {
    /* ---------- SYSTEM (ecobee frame) ---------- */
    set_text_if(sys_mode_val, mode_en[m]);
    set_text_if(sys_com_val, S.vac_on ? "Vacation" : prof_names[dprof]);
    {
      static const int mvals[4] = {1, 2, 3, 0}; /* rows: Heat Cool Auto Off */
      picker_mark(&pk_sys_mode, mvals, m);
      static const int cvals[4] = {0, 1, 2, 3}; /* Home Away Sleep Manual */
      picker_mark(&pk_sys_com, cvals, S.vac_on ? -1 : dprof);
    }
    uint32_t sc = C_CYAN_HEX;
    if (!sht_ok) { snprintf(buf, sizeof(buf), "Wall sensor not responding"); sc = C_RED_HEX; }
    else if (m == 0) { snprintf(buf, sizeof(buf), "No Equipment Running"); }
    else if (m == 1) { char tb[16]; fmt_sp_bare(tb, sizeof(tb), eh);
      snprintf(buf, sizeof(buf), rtf < eh - 0.2f ? "Heating to %s" : "Holding %s", tb); }
    else if (m == 2) { char tb[16]; fmt_sp_bare(tb, sizeof(tb), ec);
      snprintf(buf, sizeof(buf), rtf > ec + 0.2f ? "Cooling to %s" : "Holding %s", tb); }
    else { char hb[16], cb[16]; fmt_sp_bare(hb, sizeof(hb), eh); fmt_sp_bare(cb, sizeof(cb), ec);
      snprintf(buf, sizeof(buf), "Auto · heat %s · cool %s", hb, cb); }
    set_text_if(sys_status, buf);
    set_text_color_if(sys_status, lv_color_hex(sc), LV_PART_MAIN);
  }
  if (act == g_scr[SCR_FAN]) {
    /* ---------- FAN (segment Auto/On + circulation) ---------- */
    for (int i = 0; i < 2; i++) {
      bool sel = (i == 0) ? (S.fan_mode == 0) : (S.fan_mode != 0);
      set_bg_color_if(fan_seg_btn[i], lv_color_hex(SEL_LIGHT), LV_PART_MAIN);
      set_bg_opa_if(fan_seg_btn[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
      set_text_color_if(fan_seg_lbl[i], sel ? lv_color_hex(ON_LIGHT) : C_TEXT, LV_PART_MAIN);
    }
    if (S.fan_mode != 0) {
      static const char *spd[4] = {"", "Low", "Medium", "High"};
      snprintf(buf, sizeof(buf),
               "Your fan is set to run continuously (%s).\n\nYou can change your fan's minimum hourly runtime by tapping the setting below.",
               spd[S.fan_mode]);
    } else if (S.circ_min == 0) {
      snprintf(buf, sizeof(buf),
               "Your fan currently has no minimum runtime.\n\nYou can change your fan's minimum hourly runtime by tapping the setting below.");
    } else {
      snprintf(buf, sizeof(buf),
               "Your fan runs at least %d minutes every hour.\n\nYou can change your fan's minimum hourly runtime by tapping the setting below.",
               S.circ_min);
    }
    set_text_if(fan_note, buf);
    snprintf(buf, sizeof(buf), "%d min / hr", S.circ_min);
    set_text_if(fan_circ_val, buf);
    static const int cvals[7] = {0, 5, 10, 15, 20, 25, 30};
    picker_mark(&pk_fan_circ, cvals, S.circ_min);
  }
  if (act == g_scr[SCR_SCHEDULE] || act == g_scr[SCR_PROFEDIT]) {
    /* ---------- SCHEDULE + PROFILE EDITOR ---------- */
    { char pb[40]; fmt_pair(pb, sizeof(pb), S.night_h, S.night_c);
      snprintf(buf, sizeof(buf), "Night · 0:00–10:00 · %s", pb); }
    set_text_if(sch_night, buf);
    { char pb[40]; fmt_pair(pb, sizeof(pb), S.day_h, S.day_c);
      snprintf(buf, sizeof(buf), "Day · 10:00–17:30 · %s", pb); }
    set_text_if(sch_day, buf);
    { char pb[40]; fmt_pair(pb, sizeof(pb), S.eve_h, S.eve_c);
      snprintf(buf, sizeof(buf), "Evening · 17:30–24:00 · %s", pb); }
    set_text_if(sch_eve, buf);
    {
      static const char *pn[3] = {"Day", "Evening", "Night"};
      int ph = (S.prof_edit == 0) ? S.day_h : (S.prof_edit == 1) ? S.eve_h : S.night_h;
      int pc = (S.prof_edit == 0) ? S.day_c : (S.prof_edit == 1) ? S.eve_c : S.night_c;
      set_text_if(pe_title, pn[S.prof_edit]);
      fmt_sp(buf, sizeof(buf), ph); set_text_if(pe_h_val, buf);
      fmt_sp(buf, sizeof(buf), pc); set_text_if(pe_c_val, buf);
    }
  }
  if (act == g_scr[SCR_COMFORT] || act == g_scr[SCR_MENU]) {
    /* ---------- COMFORT (+ menu sub-lines) ---------- */
    {
      snprintf(buf, sizeof(buf), "HVAC Mode: %s", mode_en[m]);
      set_text_if(menu_val_system, buf);
      snprintf(buf, sizeof(buf), "Active: %s", S.vac_on ? "Vacation" : prof_names[dprof]);
      set_text_if(menu_val_comfort, buf);
    }
    fmt_pair(buf, sizeof(buf), S.home_h, S.home_c);
    set_text_if(com_t_home, buf);
    fmt_pair(buf, sizeof(buf), S.away_h, S.away_c);
    set_text_if(com_t_away, buf);
    fmt_pair(buf, sizeof(buf), S.sleep_h, S.sleep_c);
    set_text_if(com_t_sleep, buf);
    snprintf(buf, sizeof(buf), "Now: %s", S.vac_on ? "Vacation" : prof_names[dprof]);
    set_text_if(com_active, buf);
    for (int i = 0; i < 3; i++) {
      bool on = (!S.vac_on && dprof == i);
      set_border_color_if(com_cards[i], lv_color_hex(on ? C_CYAN_HEX : CARD_BD), LV_PART_MAIN);
      set_border_width_if(com_cards[i], on ? 2 : 1, LV_PART_MAIN);
      set_hidden_if(com_chks[i], !on);
    }
  }
  if (act == g_scr[SCR_SENSORS]) {
    /* ---------- SENSORS ---------- */
    if (sht_ok) {
      fmt_meas_f(buf, sizeof(buf), (double)rtf, 1);
      set_text_if(sen_vals[panel_reference::kWall], buf);
    }
    set_hidden_if(sen_rows[panel_reference::kWall], !sht_ok);
    for (int s = 0; s < BLE_SLOT_COUNT; ++s) {
      const int source = room_source(s);
      const bool assigned = readings.names[s] != nullptr;
      set_hidden_if(sen_rows[source], !assigned);
      if (!assigned) continue;

      set_text_if(sen_names[s], readings.names[s]);
      float tc = readings.rooms[s];
      if (isfinite(tc)) {
        panel_temp::format_measured_c(buf, sizeof(buf), tc, units_c(), 1, true);
        set_text_if(sen_vals[source], buf);
      } else if (ble_last_display_temp_c(s, &tc)) {
        char last[32];
        panel_temp::format_measured_c(last, sizeof(last), tc, units_c(), 1, true);
        snprintf(buf, sizeof(buf), "Last %s", last);
        set_text_if(sen_vals[source], buf);
      } else {
        set_text_if(sen_vals[source], "Waiting for sensor");
      }
    }
    const auto average = readings.average();
    set_hidden_if(sen_rows[panel_reference::kAverage], average.count == 0);
    if (average.count) {
      panel_temp::format_measured_c(buf, sizeof(buf), average.temperature, units_c(), 1, true);
      set_text_if(sen_vals[panel_reference::kAverage], buf);
    }
    for (int i = 0; i < BLE_SLOT_COUNT + 2; ++i)
      set_hidden_if(sen_chks[i], ambient.source != i);
  }
  if (act == g_scr[SCR_BLESENS]) {
    ble_shown_count = ble_search_results(ble_shown);
    if (ble_scanning()) {
      set_text_if(ble_scan_val, "Searching...");
    } else if (ble_scan_failed()) {
      set_text_if(ble_scan_val, "Scan failed");
    } else if (ble_shown_count == 0) {
      set_text_if(ble_scan_val, "No sensors found");
    } else {
      snprintf(buf, sizeof(buf), "%d sensor%s found", ble_shown_count,
               ble_shown_count == 1 ? "" : "s");
      set_text_if(ble_scan_val, buf);
    }
    for (int i = 0; i < BLE_DISCOVERED_MAX; i++) {
      if (i >= ble_shown_count) {
        set_hidden_if(ble_rows[i], true);
        continue;
      }
      set_hidden_if(ble_rows[i], false);
      const BleDiscovered &sensor = ble_shown[i];
      const int room = ble_room_slot(sensor.mac);
      char name[BLE_SENSOR_NAME_SIZE];
      sensor_display_name(sensor, name);
      set_text_if(ble_row_name[i], room >= 0 ? ble_room_name(room) : name);
      char tb[16];
      panel_temp::format_measured_c(tb, sizeof(tb), sensor.temp_c, units_c(), 1, true);
      if (room >= 0) {
        snprintf(buf, sizeof(buf), "Assigned  ·  %s  %d%%", tb, (int)sensor.battery_pct);
      } else if (sensor.name[0]) {
        snprintf(buf, sizeof(buf), "%s  %d%%   %02X:%02X:%02X", tb, (int)sensor.battery_pct,
                 (unsigned)sensor.mac[3], (unsigned)sensor.mac[4], (unsigned)sensor.mac[5]);
      } else {
        snprintf(buf, sizeof(buf), "%s  %d%%", tb, (int)sensor.battery_pct);
      }
      set_text_if(ble_row_val[i], buf);
      sig_bars_set(ble_row_bar[i], signal_level(ble_shown[i].rssi));
    }
  }
  if (act == g_scr[SCR_VACATION]) {
    /* ---------- VACATION ---------- */
    snprintf(buf, sizeof(buf), "%d", S.vac_days); set_text_if(lbl_vac_days, buf);
    fmt_sp(buf, sizeof(buf), S.vac_h); set_text_if(lbl_vac_h, buf);
    fmt_sp(buf, sizeof(buf), S.vac_c); set_text_if(lbl_vac_c, buf);
  }
  if (act == g_scr[SCR_REMINDERS] || act == g_scr[SCR_MENU]) {
    /* ---------- REMINDERS ---------- */
    snprintf(buf, sizeof(buf), "%d of 1000 h", (int)S.filter_hours);
    set_text_if(lbl_filter_val, buf);
    if (lv_bar_get_value(bar_filter) != (int32_t)S.filter_hours)
      lv_bar_set_value(bar_filter, (int)S.filter_hours, LV_ANIM_OFF);
    snprintf(buf, sizeof(buf), "%d", S.wd_noheat); set_text_if(lbl_wd_noheat, buf);
    snprintf(buf, sizeof(buf), "%d", S.wd_long); set_text_if(lbl_wd_long, buf);
    fmt_sp(buf, sizeof(buf), S.alert_low); set_text_if(lbl_alert_low, buf);
    snprintf(buf, sizeof(buf), "%d%%", S.alert_hum); set_text_if(lbl_alert_hum, buf);
  }
  if (act == g_scr[SCR_BRIGHTNESS] || act == g_scr[SCR_VOLUME] || act == g_scr[SCR_MENU]) {
    /* ---------- BRIGHTNESS / VOLUME ---------- */
    set_hidden_if(lux_row, !tsl_ok);
    if (tsl_ok) { snprintf(buf, sizeof(buf), "Now: %.0f lx", luxv); set_text_if(lbl_lux_val, buf); }
    /* rounded percent: bright_man is a float fraction and the
     * plain (int) cast shows 69 for a stored 70 (0.7f * 100 is
     * just under 70); the stepper label and the Settings value
     * are the same number and must agree */
    int bright_pct = (int)(S.bright_man * 100.0f + 0.5f);
    if (S.bright_auto) snprintf(buf, sizeof(buf), "Auto");
    else snprintf(buf, sizeof(buf), "%d%%", bright_pct);
    set_text_if(set_val_bright, buf);
    snprintf(buf, sizeof(buf), "%d", bright_pct);
    set_text_if(lbl_bright_val, buf);
    snprintf(buf, sizeof(buf), "%d%%", S.vol_pct);
    set_text_if(set_val_vol, buf);
    /* the Volume screen's slider follows S.vol_pct (it is the
     * only writer while its screen is up, but a value restored
     * at boot or changed elsewhere must land on the knob) */
    if (act == g_scr[SCR_VOLUME] && vol_slider &&
        lv_slider_get_value(vol_slider) != S.vol_pct)
      lv_slider_set_value(vol_slider, S.vol_pct, LV_ANIM_OFF);
  }
  if (act == g_scr[SCR_MENU])
    set_text_if(menu_val_wifi, g_wifi_connected ? g_wifi_ssid : "Not connected");
  if (act == g_scr[SCR_ABOUT]) {
    set_text_if(about_ip, g_wifi_connected ? g_wifi_ip : "—");
    set_text_if(about_ver, PANEL_FW_VERSION_TEXT);
    uint32_t s = g_uptime_s;
    if (s >= 86400) snprintf(buf, sizeof(buf), "%lu d %lu h", s / 86400, (s % 86400) / 3600);
    else if (s >= 3600) snprintf(buf, sizeof(buf), "%lu h %lu min", s / 3600, (s % 3600) / 60);
    else snprintf(buf, sizeof(buf), "%lu min", s / 60);
    set_text_if(about_up, buf);
  }
  if (act == g_scr[SCR_WIFI]) {
    const bool conn = g_wifi_connected;
    set_text_if(lbl_wifi_status, conn ? "Connected" : "Not connected");
    set_text_if(lbl_wifi_ssid, conn ? g_wifi_ssid : "—");
    set_text_if(lbl_wifi_sig, conn ? "" : "—");
    sig_bars_show(wifi_sig_bar, conn);
    if (conn) sig_bars_set(wifi_sig_bar, signal_level(g_wifi_rssi));
    set_text_if(lbl_wifi_ip, conn ? g_wifi_ip : "—");
    bool show_err = g_wifi_err[0] != 0;
    set_hidden_if(wifi_err_lbl, !show_err);
    if (show_err) set_text_if(wifi_err_lbl, g_wifi_err);
    /* the action row always names the action (owner,
     * 2026-12-09: no state narration anywhere on this screen) */
    set_text_if(wifi_act_val, conn ? "Change network" : "Choose a network");
  }
  if (act == g_scr[SCR_WIFINETS]) {
    /* ---------- WI-FI network list ---------- */
    int wst = g_wifi_state;
    bool conn = g_wifi_connected;
    /* refill the rows (and the W4 copy the taps read) once per
     * result set; the previous list stays up while a rescan runs */
    static uint32_t wifi_rows_gen = UINT32_MAX;
    static bool wifi_rows_conn = false;
    static char wifi_rows_ssid[33] = "";
    uint32_t gen = g_scan_gen;
    if (wifi_rows_gen != gen || wifi_rows_conn != conn ||
        strcmp(wifi_rows_ssid, g_wifi_ssid) != 0) {
      wifi_rows_gen = gen;
      wifi_rows_conn = conn;
      snprintf(wifi_rows_ssid, sizeof(wifi_rows_ssid), "%s", g_wifi_ssid);
      int n = g_scan_count;
      if (n < 0) n = 0;
      if (n > WIFI_SCAN_MAX) n = WIFI_SCAN_MAX;
      /* one row per SSID (mesh / multi-AP networks repeat it),
       * keeping the strongest signal */
      int m = 0;
      for (int i = 0; i < n; i++) {
        const ScanNet &sn = g_wifi_scan_list[i];
        int k = 0;
        while (k < m && strcmp(wifi_shown[k].ssid, sn.ssid) != 0) k++;
        if (k == m) wifi_shown[m++] = sn;
        else if (sn.rssi > wifi_shown[k].rssi) wifi_shown[k] = sn;
      }
      n = m;
      wifi_shown_count = n;
      for (int i = 0; i < n; i++) {
        set_text_if(wifi_row_ssid[i], wifi_shown[i].ssid);
        bool cur = conn && strcmp(wifi_shown[i].ssid, g_wifi_ssid) == 0;
        lv_color_t color = cur ? C_CYAN : C_TEXT;
        if (!lv_color_eq(lv_obj_get_style_text_color(wifi_row_ssid[i], LV_PART_MAIN), color))
          lv_obj_set_style_text_color(wifi_row_ssid[i], color, 0);
        sig_bars_set(wifi_row_bar[i], signal_level(wifi_shown[i].rssi));
      }
      for (int i = 0; i < WIFI_SCAN_MAX; i++)
        set_hidden_if(wifi_rows[i], i >= wifi_shown_count);
    }
    if (wst == WIFI_UI_SCANNING) {
      set_text_if(wifi_scan_val, "Searching...");
    } else if (g_scan_failed) {
      set_text_if(wifi_scan_val, "Scan failed");
    } else if (wifi_shown_count == 0) {
      set_text_if(wifi_scan_val, "No networks found");
    } else {
      snprintf(buf, sizeof(buf), "%d network%s found", wifi_shown_count,
               wifi_shown_count == 1 ? "" : "s");
      set_text_if(wifi_scan_val, buf);
    }
  }
  if (act == g_scr[SCR_WEATHER]) {
    /* ---------- WEATHER (Open-Meteo via net.cpp) ---------- */
    set_text_if(wx_zip_val, g_wx_zip[0] ? g_wx_zip : "Not set");
    if (g_wx.has) {
      fmt_meas_f(buf, sizeof(buf), (double)g_wx.temp_f, 0);
      set_text_if(wx_temp, buf);
      set_text_if(wx_cond, wx_condition_text(g_wx.code));
      set_text_if(wx_place, g_wx.place);
      { char hb[16], lb[16];
        fmt_meas_f(hb, sizeof(hb), (double)g_wx.hi_f, 0);
        fmt_meas_f(lb, sizeof(lb), (double)g_wx.lo_f, 0);
        snprintf(buf, sizeof(buf), "High %s · Low %s", hb, lb); }
      set_text_if(wx_hilo, buf);
    } else {
      set_text_if(wx_temp, "--");
      set_text_if(wx_cond, g_wx_zip[0] ? "No data yet" : "Set ZIP code");
      set_text_if(wx_place, "");
      set_text_if(wx_hilo, "");
    }
  }
  if (act == g_scr[SCR_STATS]) {
    /* ---------- STATS ---------- */
    snprintf(buf, sizeof(buf), "%d min", S.stat_heat_min); set_text_if(st_heat, buf);
    snprintf(buf, sizeof(buf), "%d min", S.stat_cool_min); set_text_if(st_cool, buf);
    snprintf(buf, sizeof(buf), "%d min", S.stat_fan_min); set_text_if(st_fan, buf);
    snprintf(buf, sizeof(buf), "%d", S.stat_cycles); set_text_if(st_cyc, buf);
  }
  if (act == g_scr[SCR_SETTINGS] || act == g_scr[SCR_TIME]) {
    /* ---------- TIME (Settings row value + Time screen) ---------- */
    snprintf(buf, sizeof(buf), "%s · %s",
             S.time_auto ? "Auto" : "Manual",
             S.time_12h ? "12-hour" : "24-hour");
    set_text_if(set_val_time, buf);
    seg2_paint(&units_seg, S.units_c ? 1 : 0);
  }
  if (act == g_scr[SCR_TIME]) {
    panel_clock::ClockText ct;
    if (clk_ok && panel_clock::format(clk_h, clk_m, S.time_12h != 0, ct)) {
      if (ct.ampm[0]) snprintf(buf, sizeof(buf), "%s %s", ct.hm, ct.ampm);
      else snprintf(buf, sizeof(buf), "%s", ct.hm);
    } else {
      snprintf(buf, sizeof(buf), "--:--");
    }
    set_text_if(tm_cur_val, buf);
    seg2_paint(&tm_src_seg, S.time_auto ? 0 : 1);
    seg2_paint(&tm_fmt_seg, S.time_12h ? 0 : 1);
    set_text_if(tm_zip_val, g_wx_zip[0] ? g_wx_zip : "Not set");
    bool manual = S.time_auto == 0;
    set_hidden_if(tm_edit_rows[0], !manual);
    set_hidden_if(tm_edit_rows[1], !manual);
    set_hidden_if(tm_edit_rows[2], !manual || !S.time_12h);
    if (manual) {
      bool pm = false;
      int hd = S.time_12h ? panel_clock::hour12_from_24(clk_h, pm) : clk_h;
      if (S.time_12h) snprintf(buf, sizeof(buf), "%d", hd);
      else snprintf(buf, sizeof(buf), "%02d", hd);
      set_text_if(tm_hour_val, buf);
      snprintf(buf, sizeof(buf), "%02d", clk_m);
      set_text_if(tm_min_val, buf);
      panel_clock::hour12_from_24(clk_h, pm);
      set_text_if(tm_ampm_val, pm ? "PM" : "AM");
    }
  }
  if (act == g_scr[SCR_SCHEDULE] || act == g_scr[SCR_VACATION] ||
      act == g_scr[SCR_SETTINGS] || act == g_scr[SCR_BRIGHTNESS] || act == g_scr[SCR_PIN_SETTINGS]) {
    /* ---------- TOGGLES (sync checked state + caption) ---------- */
    struct Tg { lv_obj_t *btn; lv_obj_t *lbl; int val; };
    Tg tgs[6] = {
      {tog_btn[TG_PROFILES], tog_lbl[TG_PROFILES], S.profiles_on},
      {tog_btn[TG_VAC], tog_lbl[TG_VAC], S.vac_on},
      {tog_btn[TG_NIGHT], tog_lbl[TG_NIGHT], S.night_mode},
      {tog_btn[TG_SND], tog_lbl[TG_SND], S.snd_touch},
      {tog_btn[TG_PIN], tog_lbl[TG_PIN], S.pin_enabled},
      {tog_btn[TG_BAUTO], tog_lbl[TG_BAUTO], S.bright_auto},
    };
    for (int i = 0; i < 6; i++) {
      bool on = tgs[i].val != 0;
      if (on != lv_obj_has_state(tgs[i].btn, LV_STATE_CHECKED)) {
        if (on) lv_obj_add_state(tgs[i].btn, LV_STATE_CHECKED);
        else lv_obj_remove_state(tgs[i].btn, LV_STATE_CHECKED);
      }
      set_text_if(tgs[i].lbl, on ? "On" : "Off");
    }
  }
  if (act == g_scr[SCR_PIN]) {
    /* ---------- PIN: title by flow step, dots, message ---------- */
    static const char *pin_titles[4] = {
      "Enter PIN", "Current PIN", "New PIN", "Repeat new PIN"
    };
    set_text_if(pin_title, pin_titles[S.pin_mode & 3]);
    int len = (int)strlen(S.pin_buf);
    for (int i = 0; i < 4; i++)
      set_bg_opa_if(pin_dots_c[i], (i < len) ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    long lock_s = pin_lock_seconds();
    if (lock_s > 0) {
      snprintf(buf, sizeof(buf), "Locked — try again in %ld s", lock_s);
      set_text_if(pin_msg, buf);
      set_hidden_if(pin_msg, false);
    } else if (S.pin_note == 1) {
      set_text_if(pin_msg, "Wrong PIN");
      set_hidden_if(pin_msg, false);
    } else if (S.pin_note == 2 || S.pin_note == 3) {
      set_text_if(pin_msg, S.pin_note == 2 ? "PINs do not match" : "Could not save PIN. Try again.");
      set_hidden_if(pin_msg, false);
    } else {
      set_hidden_if(pin_msg, true);
    }
  }
  if (act == g_scr[SCR_PIN_SETTINGS]) {
    if (S.pin_enabled) lv_obj_remove_state(pin_change_row, LV_STATE_DISABLED);
    else lv_obj_add_state(pin_change_row, LV_STATE_DISABLED);
  }
}
