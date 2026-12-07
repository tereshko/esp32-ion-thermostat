/* Panel UI implementation — PORTRAIT 320x480, ecobee new-UI design
 * tokens applied (panel/ECOBEE-DESIGN-TOKENS.md, research
 * 2026-12-04: colors sampled from the owner's ecobee photos with
 * PIL, typeface = Nunito by measured digit-glyph match).
 * Every screen is built once at boot (build_all_screens). Event
 * handlers only mutate PanelState, call refresh_ui(true) and go().
 * No screen is ever created or deleted after boot. */
#include "ui.h"
#include "fonts.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

PanelState S = {
  1, 0, 15,                 /* ui_mode, fan_mode, circ_min */
  70, 76,                   /* heat_sp, cool_sp */
  72, 76, 62, 82, 68, 78,   /* home, away, sleep */
  70, 74, 71, 75, 68, 76,   /* day, eve, night */
  -1, 0, 0, 0,              /* last_period, active_profile, profiles_on, prof_edit */
  0, 7, 55, 85,             /* vac_on, vac_days, vac_h, vac_c */
  3,                        /* ref_source */
  0.85f, 1, 0.0f,           /* bright_man, bright_auto, bright_cur */
  1, 0, 0, 70,              /* night_mode, snd_touch, pin_enabled, vol_pct */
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
  "voice", "door"
};

int eff_heat(void) { return S.vac_on ? S.vac_h : S.heat_sp; }
int eff_cool(void) { return S.vac_on ? S.vac_c : S.cool_sp; }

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
 * transitions (PIN ok, door buttons) ride go(MAIN)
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

/* ================= colors (ECOBEE-DESIGN-TOKENS.md) ================= */
#define C_TEXT   lv_color_hex(0xFFFFFF)
#define C_MUT    lv_color_hex(0xB5B5B5)   /* neutral light gray on black (was blue-tinted) */
#define C_DIM    lv_color_hex(0x808080)   /* neutral gray on black (was blue-tinted) */
#define C_CYAN   lv_color_hex(0x1668DC)   /* ecobee accent blue: official pdp_closeup render,
                                           * modal cluster #1666DC / area median #156AE6
                                           * (2026-12-04 daylight pass). Name kept from the
                                           * cyan era; this is THE accent for cool mode,
                                           * menu sub-lines, humidity, bar icons, pills */
#define C_HEAT   lv_color_hex(0xF58220)   /* ecobee heating orange (full saturation;
                                           * official Lite render strokes over black: #C24C19) */
#define C_COOL   lv_color_hex(0x4DA3FF)   /* bright cool blue for cool-STATE coloring
                                           * only (UI report 2026-12-07: 8.0:1 on black,
                                           * on par with C_HEAT, where C_CYAN measures
                                           * 4.0:1). The chrome/selection accent stays
                                           * C_CYAN; only state sites use C_COOL. */
#define C_GREEN  lv_color_hex(0x7FD08A)
#define C_RED    lv_color_hex(0xFF6B6B)
#define BG_TOP   0x000000                 /* BLACK — corrected 2026-12-04: the blue background
                                           * was an artifact of the owner's phone night-mode
                                           * processing of his photos. Official daylight renders
                                           * (lite_front, support_homescreen) measure the
                                           * screen background as pure #000000 */
#define BG_BOT   0x000000                 /* flat black, NO gradient (both stops #000) */
#define PANEL_BG 0x1F1F1F                 /* dropdowns / cards: neutral dark gray on black
                                           * (official lite_front render neutral band median) */
#define DIVIDER  0x2E2E2E                 /* hairlines: neutral gray (renders: #2A2A2A-#363636) */
#define SEL_LIGHT 0xDCE6F2                /* ecobee selection fill: the picked row / active
                                           * hub tab / picked segment is a LIGHT card with
                                           * DARK text (owner photos: mode picker, fan
                                           * segment, bottom-bar "72" disc) */
#define ON_LIGHT 0x12233D                 /* dark navy text/glyph on SEL_LIGHT */
#define CARD_BD  0x333333
#define TOG_OFF  0x2A2A2A
#define TOG_BD   0x484848
#define STANDBY_BG 0x000000

/* ================= widget helpers ================= */
static lv_obj_t *mk_btn(lv_obj_t *p) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  return b;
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
  lv_obj_t *l = L(p, x, y, &font_18, C_DIM, txt);
  lv_obj_set_width(l, w);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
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

/* ---- name/value row fit (owner defect 2026-12-04: on About,
 * "Ion thermostat" ran INTO its value "SYST0101CW · v4.79" —
 * labels were sized to their initial text and the right-aligned
 * value, re-measured on refresh, slid left over the name).
 * Rule for every name+value row: the value owns a fixed zone at
 * the right edge, sized by the WORST string it can ever show;
 * the name gets whatever width remains and clips with an
 * ellipsis instead of colliding. ---- */
static void name_cap(lv_obj_t *name, int w) {
  lv_obj_set_width(name, w);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}
static void row_pair_fit(lv_obj_t *name, lv_obj_t *val, int row_w, int name_x,
                         int right_inset, const lv_font_t *vf, const char *worst) {
  lv_point_t sz;
  lv_text_get_size(&sz, worst, vf, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  int vw = (int)sz.x + 4;
  if (vw > row_w - 120) vw = row_w - 120;
  lv_obj_set_width(val, vw);
  lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
  lv_label_set_long_mode(val, LV_LABEL_LONG_DOT);
  int nw = row_w - right_inset - vw - name_x - 8;
  if (nw < 60) nw = 60;
  name_cap(name, nw);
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
  lv_obj_set_style_bg_grad_color(scr, lv_color_hex(BG_BOT), 0);
  lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
}
static void style_rowbtn(lv_obj_t *o, uint32_t line) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_border_width(o, 1, 0);
  lv_obj_set_style_border_color(o, lv_color_hex(line), 0);
  lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
}
static void style_pill(lv_obj_t *o, uint32_t col) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(o, 2, 0);
  lv_obj_set_style_border_color(o, lv_color_hex(col), 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
}
static void style_plain_obj(lv_obj_t *o) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_scrollable(o, false);
}

/* ---- drawn outline icons (ecobee chrome) ----
 * The owner's ecobee uses THIN OUTLINE icons; the Material font
 * only ships solid glyphs (its gear is a chunky filled cog at any
 * size), so the gear, hamburger, X, chevrons and the humidity
 * droplet are drawn with lines/arcs in the proportions measured
 * from the ref photos (panel/ECOBEE-DESIGN-TOKENS.md). */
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

/* outline cog as ONE closed polyline (outer tooth tips + valley
 * points) plus an arc hub; two static point buffers because
 * lv_line keeps the pointer: 30 px (main) and 22 px (bottom bar) */
static void make_gear(lv_obj_t *p, int cx, int cy, int size, lv_color_t col) {
  static lv_point_precise_t pts_big[33], pts_small[33];
  static bool init_big = false, init_small = false;
  lv_point_precise_t *pts = (size > 26) ? pts_big : pts_small;
  bool *init = (size > 26) ? &init_big : &init_small;
  if (!*init) {
    *init = true;
    const float R = size * 0.46f, r = size * 0.375f, c = size / 2.0f;
    const float da = 12.0f * (float)M_PI / 180.0f, dv = 22.5f * (float)M_PI / 180.0f;
    int n = 0;
    for (int i = 0; i < 8; i++) {
      float a = (float)i * 45.0f * (float)M_PI / 180.0f;
      pts[n++] = {(lv_value_precise_t)(c + R * cosf(a - da)), (lv_value_precise_t)(c + R * sinf(a - da))};
      pts[n++] = {(lv_value_precise_t)(c + R * cosf(a + da)), (lv_value_precise_t)(c + R * sinf(a + da))};
      pts[n++] = {(lv_value_precise_t)(c + r * cosf(a + dv * 0.55f)), (lv_value_precise_t)(c + r * sinf(a + dv * 0.55f))};
      pts[n++] = {(lv_value_precise_t)(c + r * cosf(a + dv)), (lv_value_precise_t)(c + r * sinf(a + dv))};
    }
    pts[n] = pts[0];
  }
  lv_obj_t *l = mk_line(p, pts, 33, 2, col);
  lv_obj_set_pos(l, cx - size / 2, cy - size / 2);
  /* hub: a 16-point polyline ring, NOT an lv_arc (boot-loop
   * hardening 2026-12-04: the arc widget with 0..360 bg angles,
   * a full value and the knob style removed was the one exotic
   * widget in the drawn chrome; a plain line cannot misbehave) */
  static lv_point_precise_t hub_big[17], hub_small[17];
  static bool hub_init_big = false, hub_init_small = false;
  lv_point_precise_t *hp = (size > 26) ? hub_big : hub_small;
  bool *hinit = (size > 26) ? &hub_init_big : &hub_init_small;
  if (!*hinit) {
    *hinit = true;
    const float hr = size * 0.15f, hc = size / 2.0f;
    for (int i = 0; i <= 16; i++) {
      float a = (float)i * 22.5f * (float)M_PI / 180.0f;
      hp[i] = {(lv_value_precise_t)(hc + hr * cosf(a)), (lv_value_precise_t)(hc + hr * sinf(a))};
    }
  }
  lv_obj_t *hub = mk_line(p, hp, 17, 2, col);
  lv_obj_set_pos(hub, cx - size / 2, cy - size / 2);
}

/* hamburger: three rounded bars (the font glyph is too thin;
 * the photo's bars are ~3 px at our scale) */
static void make_burger(lv_obj_t *p, int cx, int cy, lv_color_t col) {
  for (int i = -1; i <= 1; i++) {
    lv_obj_t *l = lv_obj_create(p);
    lv_obj_set_size(l, 19, 3);
    lv_obj_set_pos(l, cx - 9, cy + i * 6 - 1);
    lv_obj_set_style_bg_color(l, col, 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 1, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_clickable(l, false); lv_obj_set_scrollable(l, false);
  }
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

/* fan with 4 blades for the hub bottom bar (owner photo
 * ecobee-fan-live.jpg): the Material Icons file has NO fan glyph
 * (verified by bitmap decode — E568 is a location pin), so the
 * blades are drawn: four teardrop petals rotated 90 deg apart
 * around a small hub ring, in a 24x24 box centered on (cx,cy).
 * Petal outline points are computed once into static buffers
 * (lv_line keeps the pointer). */
/* If rec is non-NULL it receives the 5 line objects (4 blades +
 * hub ring) so refresh can recolor the icon by fan state (F3). */
static void make_fan_icon(lv_obj_t *p, int cx, int cy, lv_color_t col, lv_obj_t **rec) {
  static lv_point_precise_t blade[4][7];
  static lv_point_precise_t hub[9];
  static bool init = false;
  if (!init) {
    init = true;
    /* one petal pointing up, box coords 0..24, center (12,12) */
    static const float base[7][2] = {
      {12, 12}, {15.5f, 8}, {15.5f, 3.5f}, {12, 1.5f},
      {8.5f, 3.5f}, {9, 8}, {12, 12}
    };
    for (int k = 0; k < 4; k++) {
      for (int i = 0; i < 7; i++) {
        float x = base[i][0] - 12.0f, y = base[i][1] - 12.0f;
        float rx = x, ry = y;
        for (int r = 0; r < k; r++) { float t = rx; rx = -ry; ry = t; }
        blade[k][i] = {(lv_value_precise_t)(rx + 12.0f), (lv_value_precise_t)(ry + 12.0f)};
      }
    }
    for (int i = 0; i <= 8; i++) {
      float a = (float)i * 45.0f * (float)M_PI / 180.0f;
      hub[i] = {(lv_value_precise_t)(12.0f + 2.6f * cosf(a)), (lv_value_precise_t)(12.0f + 2.6f * sinf(a))};
    }
  }
  for (int k = 0; k < 4; k++) {
    lv_obj_t *l = mk_line(p, blade[k], 7, 2, col);
    lv_obj_set_pos(l, cx - 12, cy - 12);
    if (rec) rec[k] = l;
  }
  lv_obj_t *h = mk_line(p, hub, 9, 2, col);
  lv_obj_set_pos(h, cx - 12, cy - 12);
  if (rec) rec[4] = h;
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
static void make_x_btn(lv_obj_t *scr) {
  lv_obj_t *x = mk_btn(scr);
  lv_obj_set_size(x, 48, 44);
  lv_obj_set_pos(x, 4, 4);
  lv_obj_set_ext_click_area(x, 10);
  lv_obj_set_style_bg_opa(x, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(x, 0, 0);
  lv_obj_set_style_radius(x, 0, 0);
  lv_obj_add_event_cb(x, x_cb, LV_EVENT_CLICKED, nullptr);
  /* bold drawn X — the photo's X is heavy; the font close glyph is thin */
  static const lv_point_precise_t xp1[2] = {{2, 2}, {18, 18}};
  static const lv_point_precise_t xp2[2] = {{18, 2}, {2, 18}};
  lv_obj_t *x1 = mk_line(x, xp1, 2, 4, C_TEXT);
  lv_obj_set_pos(x1, 13, 11);
  lv_obj_t *x2 = mk_line(x, xp2, 2, 4, C_TEXT);
  lv_obj_set_pos(x2, 13, 11);
}
/* back chevron for sub screens: identical button geometry,
 * position, stroke and handler as the X — only the glyph
 * changes. Drawn (Nunito has no arrow glyphs): a left chevron
 * in the same 20x20 box the X occupies. */
static void make_back_btn(lv_obj_t *scr) {
  lv_obj_t *b = mk_btn(scr);
  lv_obj_set_size(b, 48, 44);
  lv_obj_set_pos(b, 4, 4);
  lv_obj_set_ext_click_area(b, 10);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(b, 0, 0);
  lv_obj_set_style_radius(b, 0, 0);
  lv_obj_add_event_cb(b, x_cb, LV_EVENT_CLICKED, nullptr);
  static const lv_point_precise_t bp[3] = {{17, 2}, {3, 10}, {17, 18}};
  lv_obj_t *l = mk_line(b, bp, 3, 4, C_TEXT);
  lv_obj_set_pos(l, 13, 11);
}
static lv_obj_t *make_menu_header(lv_obj_t *scr, const char *subtitle, bool sub) {
  if (sub) make_back_btn(scr); else make_x_btn(scr);
  LctrW(scr, 0, 8, 320, &font_b32, C_TEXT, "Main Menu");
  return LctrW(scr, 0, 44, 320, &font_m20, C_TEXT, subtitle);
}
static void make_title_header(lv_obj_t *scr, const char *title) {
  make_x_btn(scr);
  LctrW(scr, 0, 10, 320, &font_b32, C_TEXT, title);
}

/* ---- hub bottom bar = Main Menu screen switcher ----
 * Owner model (photos ecobee-system-live.jpg / -live2.jpg /
 * ecobee-general-live.jpg / ecobee-fan-live.jpg): the bar is NOT
 * a toolbar, it switches between the four hub pages:
 *   slot 1: circle with the LIVE room temperature = System page
 *   slot 2: drawn 4-blade fan                        = Fan page
 *   slot 3: microphone                               = Voice page
 *   slot 4: drawn gear                               = General page
 * The ACTIVE page's slot is FILLED LIGHT with a DARK glyph; the
 * other slots are outline/accent. Slot 1 is the temperature
 * circle on EVERY hub page ("--" with no sensor), never a home
 * icon. Every slot-1 label registers here so refresh_ui can keep
 * all of them current with one write loop. */
static lv_obj_t *bar_temp_lbls[24];
static int bar_temp_count = 0;
/* Running-state registries (F3, UI report 2026-12-07): one entry
 * per built bar, in the same order as bar_temp_lbls — slot 0's
 * temperature ring object, slot 1's fan line objects, and the
 * page index the bar was built active for. refresh_ui recolors
 * ring + label and the fan lines by actual demand; a bar whose
 * own page is active keeps its filled-disc build colors (the
 * page-active presentation wins on its own page). */
static lv_obj_t *bar_ring_objs[24];
static lv_obj_t *bar_fan_objs[24][5];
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
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_radius(b, 0, 0);
    bool on = (i == active);
    lv_color_t ic = on ? lv_color_hex(ON_LIGHT) : C_CYAN;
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
      lv_obj_set_style_border_color(circ, on ? lv_color_hex(SEL_LIGHT) : C_CYAN, 0);
      lv_obj_set_style_radius(circ, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_pad_all(circ, 0, 0);
      lv_obj_set_scrollable(circ, false);
      lv_obj_set_clickable(circ, false);
      lv_obj_t *tl = Lctr(circ, &font_m20, ic, "--");
      if (bar_temp_count < 24) bar_temp_lbls[bar_temp_count++] = tl;
      if (bi >= 0) bar_ring_objs[bi] = circ;
    } else if (i == 1) {
      make_fan_icon(b, 40, 24, ic, bi >= 0 ? bar_fan_objs[bi] : nullptr);
    } else if (i == 2) {
      Lctr(b, &font_icon24, ic, "\uE31D");
    } else {
      make_gear(b, 40, 24, 22, ic);
    }
    lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)targets[i]);
  }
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
  return r;
}
static lv_obj_t *row_chev(lv_obj_t *row) {
  /* bold drawn chevron — the photo's chevrons are heavy strokes,
   * the Montserrat symbol is a hairline at this size */
  static const lv_point_precise_t cp[3] = {{2, 2}, {11, 11}, {2, 20}};
  lv_obj_t *l = mk_line(row, cp, 3, 3, C_TEXT);
  lv_obj_align(l, LV_ALIGN_RIGHT_MID, -16, 0);
  return l;
}
static lv_obj_t *row_chk(lv_obj_t *row, int xoff, bool hidden) {
  lv_obj_t *c = Lrm(row, xoff, &lv_font_montserrat_20, C_CYAN, LV_SYMBOL_OK);
  if (hidden) lv_obj_set_hidden(c, true);
  return c;
}

/* checkable toggle pill (YAML tog_* pattern) */
struct TogBind { int *var; int special; }; /* special 1: profiles -> reset last_period on enable */
static TogBind tog_profiles{&S.profiles_on, 1}, tog_vac{&S.vac_on, 0}, tog_night{&S.night_mode, 0},
               tog_snd{&S.snd_touch, 0}, tog_pin{&S.pin_enabled, 0}, tog_bauto{&S.bright_auto, 0};
static lv_obj_t *tog_btn[6];
static lv_obj_t *tog_lbl[6];
enum { TG_PROFILES, TG_VAC, TG_NIGHT, TG_SND, TG_PIN, TG_BAUTO };

static void tog_cb(lv_event_t *e) {
  lv_obj_t *b = lv_event_get_target_obj(e);
  TogBind *t = (TogBind *)lv_event_get_user_data(e);
  int v = lv_obj_has_state(b, LV_STATE_CHECKED) ? 1 : 0;
  *t->var = v;
  if (t->special == 1 && v) S.last_period = -1;
  refresh_ui(true);
}
static lv_obj_t *make_toggle(lv_obj_t *p, int x, int y, TogBind *bind, int slot, const char *init) {
  lv_obj_t *b = mk_btn(p);
  lv_obj_set_size(b, 64, 32);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_checkable(b, true);
  lv_obj_set_ext_click_area(b, 8);
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(TOG_OFF), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(b, lv_color_hex(TOG_BD), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x1668DC), LV_STATE_CHECKED);
  lv_obj_add_event_cb(b, tog_cb, LV_EVENT_VALUE_CHANGED, bind);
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
                         const char **names, const int *vals, lv_event_cb_t cb) {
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
  const int cw = 244;                    /* ~76% of 320 */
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
    lv_obj_set_style_radius(row, 0, 0);
    lv_obj_set_style_border_width(row, (i == n - 1) ? 0 : 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(DIVIDER), 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    pk->lbls[i] = Lctr(row, &font_24, C_TEXT, names[i]);
    pk->rows[i] = row;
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
/* selected row = light fill + dark text (the photo's "Off") */
static void picker_mark(Picker *pk, const int *vals, int cur) {
  for (int i = 0; i < pk->n; i++) {
    bool sel = (vals[i] == cur);
    lv_obj_set_style_bg_color(pk->rows[i], lv_color_hex(SEL_LIGHT), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pk->rows[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_text_color(pk->lbls[i], sel ? lv_color_hex(ON_LIGHT) : C_TEXT, LV_PART_MAIN);
  }
}

/* ================= stepper actions (YAML on_click lambdas) ================= */
enum StepAct {
  A_ADJ_M, A_ADJ_P, A_ADJH_M, A_ADJH_P, A_ADJC_M, A_ADJC_P,
  A_PEH_M, A_PEH_P, A_PEC_M, A_PEC_P,
  A_VD_M, A_VD_P, A_VH_M, A_VH_P, A_VC_M, A_VC_P,
  A_WN_M, A_WN_P, A_WL_M, A_WL_P, A_AL_M, A_AL_P, A_AH_M, A_AH_P,
  A_BR_M, A_BR_P, A_VO_M, A_VO_P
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

static void step_cb(lv_event_t *e) {
  int a = (int)(intptr_t)lv_event_get_user_data(e);
  switch (a) {
    /* adjust, single (mode-dependent; vacation pair when vac_on).
     * Single modes only: NO pair gap here — see pair_gap_fix. */
    case A_ADJ_M:
      if (S.vac_on) {
        if (S.ui_mode == 2) { if (S.vac_c > 50) S.vac_c -= 1; }
        else { if (S.vac_h > 50) S.vac_h -= 1; }
      } else {
        if (S.ui_mode == 2) { if (S.cool_sp > 50) S.cool_sp -= 1; }
        else { if (S.heat_sp > 50) S.heat_sp -= 1; }
        S.active_profile = 3;
      } break;
    case A_ADJ_P:
      if (S.vac_on) {
        if (S.ui_mode == 2) { if (S.vac_c < 99) S.vac_c += 1; }
        else { if (S.vac_h < 85) S.vac_h += 1; }
      } else {
        if (S.ui_mode == 2) { if (S.cool_sp < 99) S.cool_sp += 1; }
        else { if (S.heat_sp < 85) S.heat_sp += 1; }
        S.active_profile = 3;
      } break;
    /* adjust, dual heat */
    case A_ADJH_M:
      if (S.vac_on) { if (S.vac_h > 50) S.vac_h -= 1; if (S.vac_c < S.vac_h + 3) S.vac_c = S.vac_h + 3; }
      else { if (S.heat_sp > 50) S.heat_sp -= 1; if (S.cool_sp < S.heat_sp + 3) S.cool_sp = S.heat_sp + 3; S.active_profile = 3; }
      break;
    case A_ADJH_P:
      if (S.vac_on) { if (S.vac_h < 85 && S.vac_h < S.vac_c - 3) S.vac_h += 1; }
      else { if (S.heat_sp < 85 && S.heat_sp < S.cool_sp - 3) S.heat_sp += 1; S.active_profile = 3; }
      break;
    /* adjust, dual cool */
    case A_ADJC_M:
      if (S.vac_on) { if (S.vac_c > S.vac_h + 3) S.vac_c -= 1; }
      else { if (S.cool_sp > S.heat_sp + 3) S.cool_sp -= 1; S.active_profile = 3; }
      break;
    case A_ADJC_P:
      if (S.vac_on) { if (S.vac_c < 99) S.vac_c += 1; }
      else { if (S.cool_sp < 99) S.cool_sp += 1; S.active_profile = 3; }
      break;
    /* profile editor */
    case A_PEH_M: {
      int *h = (S.prof_edit == 0) ? &S.day_h : (S.prof_edit == 1) ? &S.eve_h : &S.night_h;
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      if (*h > 50) *h -= 1;
      /* independent invariant, NOT guarded by the if above: cool must
       * always stay at least heat + 3, even when heat did not move */
      if (*c < *h + 3) *c = *h + 3;
    } break;
    case A_PEH_P: {
      int *h = (S.prof_edit == 0) ? &S.day_h : (S.prof_edit == 1) ? &S.eve_h : &S.night_h;
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      if (*h < 85 && *h < *c - 3) *h += 1;
    } break;
    case A_PEC_M: {
      int *h = (S.prof_edit == 0) ? &S.day_h : (S.prof_edit == 1) ? &S.eve_h : &S.night_h;
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      if (*c > *h + 3) *c -= 1;
    } break;
    case A_PEC_P: {
      int *c = (S.prof_edit == 0) ? &S.day_c : (S.prof_edit == 1) ? &S.eve_c : &S.night_c;
      if (*c < 99) *c += 1;
    } break;
    /* vacation page steppers */
    case A_VD_M: if (S.vac_days > 1) S.vac_days -= 1; break;
    case A_VD_P: if (S.vac_days < 30) S.vac_days += 1; break;
    case A_VH_M: if (S.vac_h > 50) S.vac_h -= 1; if (S.vac_c < S.vac_h + 3) S.vac_c = S.vac_h + 3; break;
    case A_VH_P: if (S.vac_h < 85 && S.vac_h < S.vac_c - 3) S.vac_h += 1; break;
    case A_VC_M: if (S.vac_c > S.vac_h + 3) S.vac_c -= 1; break;
    case A_VC_P: if (S.vac_c < 99) S.vac_c += 1; break;
    /* reminders steppers */
    case A_WN_M: if (S.wd_noheat > 5) S.wd_noheat -= 5; break;
    case A_WN_P: if (S.wd_noheat < 60) S.wd_noheat += 5; break;
    case A_WL_M: if (S.wd_long > 15) S.wd_long -= 5; break;
    case A_WL_P: if (S.wd_long < 120) S.wd_long += 5; break;
    case A_AL_M: if (S.alert_low > 40) S.alert_low -= 1; break;
    case A_AL_P: if (S.alert_low < 65) S.alert_low += 1; break;
    case A_AH_M: if (S.alert_hum > 40) S.alert_hum -= 5; break;
    case A_AH_P: if (S.alert_hum < 80) S.alert_hum += 5; break;
    /* brightness / volume steppers (the sliders are gone, owner
     * 2026-12-07: no sliders anywhere). Step 5, the ranges the
     * sliders had (brightness 15..100, volume 0..100). The step
     * is computed in integer percent, the representation the
     * slider wrote, so repeated steps cannot drift the float.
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
    case A_VO_M: if (S.vol_pct > 0) S.vol_pct = (S.vol_pct < 5) ? 0 : S.vol_pct - 5; break;
    case A_VO_P: if (S.vol_pct < 100) S.vol_pct = (S.vol_pct > 95) ? 100 : S.vol_pct + 5; break;
  }
  refresh_ui(true);
}

/* stepper pill button pair; border color is a parameter so the
 * adjust screen can carry the mode accent (orange / cyan). */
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
  stepper_btns_col(p, bx, by, bs, f, minus_act, plus_act, gap, 0x1668DC, nullptr, nullptr);
}

/* stepper value label: ONE line, never wraps (owner defect
 * 2026-12-04: on Reminders the humidity value showed "60" with
 * the "%" wrapped onto a second line below — the label was
 * 42 px wide and LVGL's default long mode is WRAP). Callers pass
 * the full free zone between the − and + buttons (48 px on both
 * stepper-row layouts), sized by the widest value any stepper
 * can show ("120", "80%"), and the long mode is CLIP: a value
 * can neither wrap nor paint outside its zone. */
static lv_obj_t *step_val(lv_obj_t *p, int x, int y, int w, const lv_font_t *f, const char *init) {
  lv_obj_t *l = LctrW(p, x, y, w, f, C_TEXT, init);
  lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
  return l;
}

/* ================= dynamic widget handles (refresh targets) ================= */
static lv_obj_t *lbl_mode_pill, *lbl_hum, *lbl_big;
static lv_obj_t *mode_pill_btn, *mode_pill_half_l, *mode_pill_half_r;
static Picker pk_main_mode, pk_sys_mode, pk_sys_com, pk_fan_circ;
static lv_obj_t *sp_pill, *sp_icon, *sp_val;
static lv_obj_t *sys_mode_val, *sys_com_val, *sys_status;
static lv_obj_t *fan_seg_btn[2], *fan_seg_lbl[2], *fan_note, *fan_circ_val;
static lv_obj_t *sb_mode, *sb_big, *sb_time, *sb_date;
static lv_obj_t *adj_single, *adj_dual, *adj_val, *adj_h_val, *adj_c_val, *adj_note;
static lv_obj_t *adj_m_btn, *adj_p_btn;
static lv_obj_t *sch_night, *sch_day, *sch_eve, *sch_d[7];
static lv_obj_t *pe_title, *pe_h_val, *pe_c_val;
static lv_obj_t *com_t_home, *com_t_away, *com_t_sleep, *com_active, *com_cards[3];
static lv_obj_t *sen_v_wall, *sen_v_avg, *sen_chks[4];
static lv_obj_t *lbl_vac_days, *lbl_vac_h, *lbl_vac_c;
static lv_obj_t *lbl_filter_val, *bar_filter, *lbl_wd_noheat, *lbl_wd_long, *lbl_alert_low, *lbl_alert_hum;
static lv_obj_t *lbl_lux_val, *set_val_bright, *set_val_vol, *lbl_vol_val, *lbl_bright_val;
static lv_obj_t *menu_val_comfort, *menu_val_system;
static lv_obj_t *lbl_wifi_status, *lbl_wifi_ssid, *lbl_wifi_sig, *lbl_wifi_ip, *menu_val_wifi;
static lv_obj_t *about_ver, *about_ip, *about_up;
static lv_obj_t *st_heat, *st_cool, *st_fan, *st_cyc;
static lv_obj_t *pin_dots_c[4], *pin_msg, *pin_title;

/* animated setpoint numbers: declarations (impl. near refresh_ui) */
struct NumAnim { int *disp; lv_obj_t *label; };
static int adj_d_val = -999, adj_d_h = -999, adj_d_c = -999;
static NumAnim na_val{&adj_d_val, nullptr}, na_h{&adj_d_h, nullptr}, na_c{&adj_d_c, nullptr};


/* ================= MAIN (ecobee new UI, portrait) =================
 * Owner ref photo ecobee-home-live.jpg is the FRAME: black
 * background; top row on ONE grid — slot centers x = 40 / 120 /
 * 200 / 280, all on the cy=31 axis: WEATHER icon (sun behind a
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
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_STATE_PRESSED);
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

  /* ---- top row on one grid: slot centers 40/120/200/280,
   * common axis cy=31 (owner defect 2026-12-04: the elements
   * floated at uneven gaps and baselines). ---- */
  /* slot 1: weather (drawn sun-behind-cloud), tap -> Weather */
  lv_obj_t *wx = ghost_btn(scr, 8, 8, 64, 46);
  make_weather_icon(wx, 32, 23, C_TEXT);
  lv_obj_add_event_cb(wx, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_WEATHER);

  /* slot 2: mode pill, centered on x=120, ONE fixed size for
   * every mode (owner defect 2026-12-07: the width followed the
   * mode word, so the pill jumped on every mode change). 74 px
   * is the widest word's former width ("Heat"/"Auto"), so the
   * padding is unchanged; refresh only swaps the label text,
   * which Lctr keeps centered in the fixed pill. */
  lv_obj_t *mode_btn = mode_pill_btn = mk_btn(scr);
  lv_obj_set_size(mode_btn, 74, 28); lv_obj_set_pos(mode_btn, 83, 17);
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
   * border to width 0 meanwhile. Points are generated once,
   * the make_gear idiom. */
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

  /* slot 3: microphone -> Voice screen, on the same 64x46
   * ghost hit area as the weather and hamburger slots. While
   * g_mic_connected is false the glyph is muted and crossed
   * out with a drawn slash (the Material mic-off look, drawn
   * because the font subsets carry no mic-off glyph).
   * Sizing (owner defect 2026-12-07: too big, off-center):
   * the glyph comes from font_icon24, whose mic ink is
   * 14x19 — the weather icon's cloud body is ~21 px of thin
   * outline and the burger 19x15, while the 30 px font's
   * solid 18x25 mic ink read oversized next to them. With
   * Lctr the 24 px advance box centers in the slot and the
   * ink lands on the slot center (32,23) like its neighbors;
   * the slash is sized to that ink box (25..39 x 14..33)
   * and crosses its center. */
  lv_obj_t *mic = ghost_btn(scr, 168, 8, 64, 46);
  Lctr(mic, &font_icon24, g_mic_connected ? C_TEXT : C_MUT, "\uE31D");
  if (!g_mic_connected) {
    static const lv_point_precise_t slash_pts[2] = {{0, 0}, {16, 21}};
    lv_obj_t *slash = mk_line(mic, slash_pts, 2, 3, C_MUT);
    lv_obj_set_pos(slash, 24, 13);
  }
  lv_obj_add_event_cb(mic, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_VOICE);

  /* slot 4: hamburger -> the Main Menu hub, landing on its
   * System page (owner-confirmed model, ecobee-system-live2.jpg) */
  lv_obj_t *burger = ghost_btn(scr, 248, 8, 64, 46);
  make_burger(burger, 32, 23, C_TEXT);
  lv_obj_add_event_cb(burger, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_SYSTEM);

  /* ---- humidity: cyan outline droplet + value, centered ----
   * On the photo the humidity row sits at ~30% of the height and
   * the droplet is a thin OUTLINE, not the filled font glyph. */
  make_droplet(scr, 133, 134, C_CYAN);
  lbl_hum = L(scr, 152, 131, &font_m24, C_CYAN, "--%");

  /* ---- huge light temperature; tap opens Adjust ----
   * ecobee shows the bare number — no degree sign (owner photo).
   * font_huge is 128 px now: "73" = 154 px wide (photo ~146). */
  lbl_big = LctrW(scr, 0, 196, 320, &font_huge, C_TEXT, "--");

  lv_obj_t *tap = ghost_btn(scr, 20, 182, 280, 190);
  lv_obj_add_event_cb(tap, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_ADJUST);

  /* ---- setpoint pill (Heat/Cool/Auto only): mode accent outline,
   * mode glyph + target value; tap opens Adjust ---- */
  sp_pill = mk_btn(scr);
  lv_obj_set_size(sp_pill, 128, 42); lv_obj_set_pos(sp_pill, 96, 352);
  style_pill(sp_pill, 0xF58220);
  sp_icon = L(sp_pill, 16, 6, &font_icon, C_HEAT, "\uE80E");
  sp_val = Lctr(sp_pill, &font_m24, C_HEAT, "70");
  lv_obj_add_event_cb(sp_pill, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_ADJUST);

  /* mode choice = centered modal card (ecobee-mode-picker.jpg),
   * built last so it opens above everything on this screen */
  static const char *dd_names[4] = {"Heat", "Cool", "Auto", "Off"};
  static const int dd_modes[4] = {1, 2, 3, 0};
  picker_build(scr, &pk_main_mode, 4, 52, dd_names, dd_modes, dd_row_cb);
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
  sb_time = LctrW(scr, 0, 300, 320, &font_44, C_MUT, "--:--");
  sb_date = LctrW(scr, 0, 356, 320, &font_20, C_DIM, "");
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

  /* single-value block */
  adj_single = lv_obj_create(scr);
  lv_obj_set_size(adj_single, 320, 210); lv_obj_set_pos(adj_single, 0, 90);
  style_plain_obj(adj_single);
  stepper_btns_col(adj_single, 26, 62, 54, &font_32, A_ADJ_M, A_ADJ_P, 214, 0xF58220,
                   &adj_m_btn, &adj_p_btn);
  /* the value is centered on the SCREEN axis x=160 (owner defect
   * 2026-12-04: "70" sat off-center): full-width label, optically
   * centered on the block's middle (buttons' axis is y=89) */
  adj_val = LctrW(adj_single, 0, 89 - lv_font_get_line_height(&font_120) / 2, 320,
                  &font_120, C_TEXT, "70");
  na_val.label = adj_val;

  /* dual-value block (Auto) */
  adj_dual = lv_obj_create(scr);
  lv_obj_set_size(adj_dual, 320, 230); lv_obj_set_pos(adj_dual, 0, 80);
  style_plain_obj(adj_dual);
  lv_obj_set_hidden(adj_dual, true);
  L(adj_dual, 20, 8, &font_icon, C_HEAT, "\uE80E");
  L(adj_dual, 56, 14, &font_b24, C_HEAT, "Heat");
  stepper_btns_col(adj_dual, 20, 52, 46, &font_24, A_ADJH_M, A_ADJH_P, 234, 0xF58220, nullptr, nullptr);
  adj_h_val = LctrW(adj_dual, 0, 75 - lv_font_get_line_height(&font_44) / 2, 320,
                    &font_44, C_TEXT, "70");
  na_h.label = adj_h_val;
  L(adj_dual, 20, 122, &font_icon, C_COOL, "\uE3AC");
  L(adj_dual, 56, 128, &font_b24, C_COOL, "Cool");
  stepper_btns_col(adj_dual, 20, 166, 46, &font_24, A_ADJC_M, A_ADJC_P, 234, 0x1668DC, nullptr, nullptr);
  adj_c_val = LctrW(adj_dual, 0, 189 - lv_font_get_line_height(&font_44) / 2, 320,
                    &font_44, C_TEXT, "76");
  na_c.label = adj_c_val;

  adj_note = LctrW(scr, 0, 322, 320, &font_m20, C_MUT, "Hold until I change it manually");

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
  name_cap(L(r, 16, 8, &font_b24, C_TEXT, name), 250);
  *sub = L(r, 16, 35, &font_m20, C_CYAN, "");
  lv_obj_set_width(*sub, 250);
  lv_label_set_long_mode(*sub, LV_LABEL_LONG_DOT);
  row_chev(r);
  lv_obj_add_event_cb(r, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)target);
  return r;
}
static lv_obj_t *menu_row1(lv_obj_t *list, const char *name, int target) {
  lv_obj_t *r = make_row(list, 58);
  name_cap(Llm(r, 16, &font_b24, C_TEXT, name), 250);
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
  apply_profile((int)(intptr_t)lv_event_get_user_data(e));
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
  style_pill(p, 0x1668DC);
  *val = Llm(p, 16, &font_m24, C_TEXT, init);
  lv_obj_set_width(*val, 140);
  lv_label_set_long_mode(*val, LV_LABEL_LONG_DOT);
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
    lv_obj_set_size(b, 123, 44);
    lv_obj_set_pos(b, 2 + i * 123, 2);
    lv_obj_set_style_radius(b, 11, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    fan_seg_lbl[i] = Lctr(b, &font_m24, C_TEXT, segn[i]);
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
  style_pill(p, 0x1668DC);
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
  Band bands[3] = {
    {&sch_night, 116, 0x14406E, "Night · 0:00–10:00", 2},
    {&sch_day, 196, 0x1668DC, "Day · 10:00–17:30", 0},
    {&sch_eve, 276, 0xC77414, "Evening · 17:30–24:00", 1},
  };
  for (int b = 0; b < 3; b++) {
    *bands[b].lbl = L(scr, 10, bands[b].y, &font_20, C_MUT, bands[b].init);
    for (int i = 0; i < 7; i++) {
      lv_obj_t *blk = lv_obj_create(scr);
      lv_obj_set_size(blk, 40, 30);
      lv_obj_set_pos(blk, 10 + i * 44, bands[b].y + 26);
      lv_obj_set_style_bg_color(blk, lv_color_hex(bands[b].col), 0);
      lv_obj_set_style_bg_opa(blk, LV_OPA_COVER, 0);
      lv_obj_set_style_border_width(blk, 0, 0);
      lv_obj_set_style_radius(blk, 8, 0);
      lv_obj_set_style_pad_all(blk, 0, 0);
      lv_obj_set_scrollable(blk, false);
    }
    /* the whole band (label + day blocks) is the tap target
     * into the period's editor */
    lv_obj_t *tap = ghost_btn(scr, 0, bands[b].y - 4, 320, 64);
    lv_obj_add_event_cb(tap, prof_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)bands[b].edit);
  }
  LctrW(scr, 0, 342, 320, &font_18, C_DIM, "Tap a period to edit its setpoints");

  /* the profiles master switch, inherited from the removed
   * Time profiles list */
  lv_obj_t *trow = lv_obj_create(scr);
  lv_obj_set_size(trow, 320, 54); lv_obj_set_pos(trow, 0, 372);
  style_rowbtn(trow, DIVIDER);
  lv_obj_set_scrollable(trow, false);
  name_cap(Llm(trow, 16, &font_b24, C_TEXT, "Time profiles on"), 216);
  make_toggle(trow, 240, 11, &tog_profiles, TG_PROFILES, "Off");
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

  /* centered ecobee detail pattern: bold label, stepper pill row under it */
  LctrW(scr, 0, 88, 320, &font_b24, C_HEAT, "Heat");
  stepper_btns_col(scr, 58, 120, 46, &font_32, A_PEH_M, A_PEH_P, 158, 0xF58220, nullptr, nullptr);
  pe_h_val = step_val(scr, 112, 128, 96, &font_32, "70°");

  LctrW(scr, 0, 196, 320, &font_b24, C_CYAN, "Cool");
  stepper_btns_col(scr, 58, 228, 46, &font_32, A_PEC_M, A_PEC_P, 158, 0x1668DC, nullptr, nullptr);
  pe_c_val = step_val(scr, 112, 236, 96, &font_32, "74°");
  make_bottom_bar(scr, -1);
}

/* ================= COMFORT PROFILES ================= */
/* Shared with the System screen's Comfort Setting pill:
 * Home/Away/Sleep load their pair, Manual (3) only marks the
 * profile — the live pair stays as the user set it. */
static void apply_profile(int p) {
  if (p == 0) { S.heat_sp = S.home_h; S.cool_sp = S.home_c; }
  else if (p == 1) { S.heat_sp = S.away_h; S.cool_sp = S.away_c; }
  else if (p == 2) { S.heat_sp = S.sleep_h; S.cool_sp = S.sleep_c; }
  S.active_profile = p;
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
    lv_obj_t *cnm = L(card, 14, 12, &font_b24, C_TEXT, cs[i].name);
    *cs[i].val = Lrm(card, -14, &font_24, C_TEXT, cs[i].init);
    lv_obj_align(*cs[i].val, LV_ALIGN_TOP_RIGHT, -14, 12);
    row_pair_fit(cnm, *cs[i].val, 288, 14, 14, &font_24, "99° / 99°");
    L(card, 14, 46, &font_18, C_MUT, "heat / cool");
    com_cards[i] = card;
    lv_obj_add_event_cb(card, comfort_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  com_active = LctrW(scr, 0, 376, 320, &font_m20, C_TEXT, "Now: Home");
  LctrW(scr, 0, 402, 320, &font_18, C_DIM, "Tap a card to activate the profile");
  make_bottom_bar(scr, -1);
}

/* ================= SENSORS ================= */
static void sensor_row_cb(lv_event_t *e) {
  S.ref_source = (int)(intptr_t)lv_event_get_user_data(e);
  refresh_ui(true);
}
static void build_sensors(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_SENSORS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Sensors", true);
  lv_obj_t *list = make_list(scr);
  struct R { const char *name; lv_obj_t **val; const char *init; };
  R rs[4] = {
    {"Nursery", nullptr, "no sensor"},
    {"Bedroom", nullptr, "no sensor"},
    {"Thermostat (wall)", &sen_v_wall, "--"},
    {"Average of all", &sen_v_avg, "--"},
  };
  for (int i = 0; i < 4; i++) {
    lv_obj_t *r = make_row(list, 56);
    lv_obj_t *nm = Llm(r, 16, &font_b24, C_TEXT, rs[i].name);
    lv_obj_t *v = Lrm(r, -44, &font_m20, C_MUT, rs[i].init);
    row_pair_fit(nm, v, 320, 16, 44, &font_m20, "no signal");
    if (rs[i].val) *rs[i].val = v;
    sen_chks[i] = row_chk(r, -12, i != 3);
    lv_obj_add_event_cb(r, sensor_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  Lfootnote(list,
      "No room BLE sensors in this build — the main screen shows the wall (panel SHT40), whatever is picked.");
  make_bottom_bar(scr, -1);
}

/* ================= VACATION ================= */
static void build_vacation(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_VACATION] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Vacation", true);
  lv_obj_t *list = make_list(scr);

  lv_obj_t *trow = make_line_row(list, 54);
  name_cap(Llm(trow, 16, &font_b24, C_TEXT, "Vacation mode"), 216);
  make_toggle(trow, 240, 11, &tog_vac, TG_VAC, "Off");

  struct V { const char *name; lv_obj_t **val; const char *init; int am, ap; };
  V vs[3] = {
    {"Days", &lbl_vac_days, "7", A_VD_M, A_VD_P},
    {"Keep at or above", &lbl_vac_h, "55°", A_VH_M, A_VH_P},
    {"Keep at or below", &lbl_vac_c, "85°", A_VC_M, A_VC_P},
  };
  for (int i = 0; i < 3; i++) {
    lv_obj_t *r = make_line_row(list, 54);
    name_cap(Llm(r, 16, &font_b24, C_TEXT, vs[i].name), 160);
    stepper_btns(r, 184, 7, 40, &font_24, vs[i].am, vs[i].ap, 88);
    *vs[i].val = step_val(r, 224, 13, 48, &font_24, vs[i].init);
  }
  Lfootnote(list,
      "While vacation is on, the vacation pair rules the main screen. Turn it off with the same switch.");
  make_bottom_bar(scr, -1);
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

  lv_obj_t *frow = make_line_row(list, 50);
  lv_obj_t *fnm = Llm(frow, 16, &font_b24, C_TEXT, "Furnace filter");
  lbl_filter_val = Lrm(frow, -16, &font_m20, C_MUT, "0 of 1000 h");
  row_pair_fit(fnm, lbl_filter_val, 320, 16, 16, &font_m20, "1000 of 1000 h");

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
  style_pill(rst, 0x1668DC);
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
    lv_obj_t *r = make_line_row(list, 50);
    name_cap(Llm(r, 16, &font_m20, C_TEXT, rs[i].name), 168);
    lv_obj_t *mn = mk_btn(r);
    lv_obj_set_size(mn, 34, 34); lv_obj_set_pos(mn, 192, 8);
    lv_obj_set_ext_click_area(mn, 8);
    style_pill(mn, 0x1668DC);
    Lctr(mn, &font_24, C_TEXT, "−");
    lv_obj_add_event_cb(mn, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)rs[i].am);
    *rs[i].val = step_val(r, 226, 13, 48, &font_24, rs[i].init);
    lv_obj_t *pl = mk_btn(r);
    lv_obj_set_size(pl, 34, 34); lv_obj_set_pos(pl, 274, 8);
    lv_obj_set_ext_click_area(pl, 8);
    style_pill(pl, 0x1668DC);
    Lctr(pl, &font_24, C_TEXT, "+");
    lv_obj_add_event_cb(pl, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)rs[i].ap);
  }
  make_bottom_bar(scr, -1);
}

/* ================= WEATHER (stub, as the YAML) ================= */
static void build_weather(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_WEATHER] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Weather", false);
  LctrW(scr, 0, 120, 320, &font_44, C_TEXT, "--");
  LctrW(scr, 0, 182, 320, &font_m20, C_MUT, "No weather source");
  lv_obj_t *n = LctrW(scr, 30, 224, 260, &font_18, C_DIM,
      "This build has no Home Assistant link, so there is no weather source. The screen comes alive if you let the panel receive data.");
  lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
  make_bottom_bar(scr, -1);
}

/* ================= BRIGHTNESS ================= */
static void build_brightness(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_BRIGHTNESS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Brightness", true);
  lv_obj_t *list = make_list(scr);
  /* stepper row, same layout as the Vacation rows (owner
   * 2026-12-07: no sliders anywhere). The value is the bare
   * percent number, like the other stepper values; the Settings
   * list keeps the "%" form. */
  lv_obj_t *brow = make_line_row(list, 54);
  name_cap(Llm(brow, 16, &font_b24, C_TEXT, "Level"), 160);
  stepper_btns(brow, 184, 7, 40, &font_24, A_BR_M, A_BR_P, 88);
  lbl_bright_val = step_val(brow, 224, 13, 48, &font_24, "85");
  lv_obj_t *lrow = lv_obj_create(list);
  lv_obj_set_width(lrow, lv_pct(100)); lv_obj_set_height(lrow, 34); lv_obj_set_flex_grow(lrow, 0);
  style_plain_obj(lrow);
  lbl_lux_val = L(lrow, 30, 4, &font_20, C_MUT, "Light sensor not connected");
  lv_obj_t *trow = make_line_row(list, 54);
  name_cap(Llm(trow, 16, &font_b24, C_TEXT, "Auto from light sensor"), 216);
  make_toggle(trow, 240, 11, &tog_bauto, TG_BAUTO, "On");
  Lfootnote(list,
      "A manual level set here turns auto off. Auto uses the TSL2591 light sensor when it is connected.");
  make_bottom_bar(scr, -1);
}

/* ================= VOLUME ================= */
static void build_volume(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_VOLUME] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Volume", true);
  lv_obj_t *list = make_list(scr);
  /* stepper row, same layout as the Vacation rows (owner
   * 2026-12-07: no sliders anywhere); bare percent number as
   * the value, like the other stepper values. */
  lv_obj_t *vrow = make_line_row(list, 54);
  name_cap(Llm(vrow, 16, &font_b24, C_TEXT, "Level"), 160);
  stepper_btns(vrow, 184, 7, 40, &font_24, A_VO_M, A_VO_P, 88);
  lbl_vol_val = step_val(vrow, 224, 13, 48, &font_24, "70");
  Lfootnote(list,
      "Speaker and amplifier are not connected yet — this is the volume of the future doorbell. The value is saved.");
  make_bottom_bar(scr, -1);
}

/* ================= WI-FI ================= */
static void build_wifi(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_WIFI] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Wi-Fi", true);
  lv_obj_t *list = make_list(scr);
  struct R { const char *name; lv_obj_t **val; const char *init; };
  R rs[5] = {
    {"Status", &lbl_wifi_status, "Not used"},
    {"Network", &lbl_wifi_ssid, "—"},
    {"Signal", &lbl_wifi_sig, "—"},
    {"IP address", &lbl_wifi_ip, "—"},
    {"Home Assistant", nullptr, "no link (by design)"},
  };
  static const char *worst[5] = {"Not used", "—", "—", "—", "no link (by design)"};
  for (int i = 0; i < 5; i++) {
    lv_obj_t *r = make_line_row(list, 48);
    lv_obj_t *nm = Llm(r, 16, &font_b24, C_TEXT, rs[i].name);
    lv_obj_t *v = Lrm(r, -16, &font_m20, C_MUT, rs[i].init);
    row_pair_fit(nm, v, 320, 16, 16, &font_m20, worst[i]);
    if (rs[i].val) *rs[i].val = v;
  }
  Lfootnote(list, "No radio in this build — flashing is by USB cable.");
  make_bottom_bar(scr, -1);
}

/* ================= SETTINGS ================= */
static void pin_change_cb(lv_event_t *e);   /* PIN section below */

static void build_settings(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_SETTINGS] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "Settings", true);
  lv_obj_t *list = make_list(scr);

  /* The panel's own settings live HERE, under the General
   * list's Settings row (manual tree; flow audit 2026-12-04
   * moved Brightness / Volume / Wi-Fi / Statistics / Voice /
   * Doorbell / About out of the General list's Panel section). */
  lv_obj_t *rb = make_row(list, 54);
  lv_obj_t *rbn = Llm(rb, 16, &font_b24, C_TEXT, "Brightness");
  set_val_bright = Lrm(rb, -40, &font_m20, C_MUT, "Auto");
  row_pair_fit(rbn, set_val_bright, 320, 16, 40, &font_m20, "100%");
  row_chev(rb);
  lv_obj_add_event_cb(rb, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_BRIGHTNESS);

  lv_obj_t *tn = make_line_row(list, 54);
  name_cap(Llm(tn, 16, &font_b24, C_TEXT, "Night mode"), 216);
  make_toggle(tn, 240, 11, &tog_night, TG_NIGHT, "On");

  lv_obj_t *ts = make_line_row(list, 54);
  name_cap(Llm(ts, 16, &font_b24, C_TEXT, "Touch sounds"), 216);
  make_toggle(ts, 240, 11, &tog_snd, TG_SND, "Off");

  lv_obj_t *rv = make_row(list, 54);
  lv_obj_t *rvn = Llm(rv, 16, &font_b24, C_TEXT, "Doorbell volume");
  set_val_vol = Lrm(rv, -40, &font_m20, C_MUT, "70%");
  row_pair_fit(rvn, set_val_vol, 320, 16, 40, &font_m20, "100%");
  row_chev(rv);
  lv_obj_add_event_cb(rv, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_VOLUME);

  lv_obj_t *tp2 = make_line_row(list, 54);
  name_cap(Llm(tp2, 16, &font_b24, C_TEXT, "PIN lock"), 216);
  make_toggle(tp2, 240, 11, &tog_pin, TG_PIN, "Off");

  lv_obj_t *rp = make_row(list, 54);
  Llm(rp, 16, &font_b24, C_TEXT, "Change PIN");
  row_chev(rp);
  lv_obj_add_event_cb(rp, pin_change_cb, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *un = make_line_row(list, 54);
  lv_obj_t *unn = Llm(un, 16, &font_b24, C_TEXT, "Units");
  lv_obj_t *unv = Lrm(un, -16, &font_m20, C_MUT, "°F");
  row_pair_fit(unn, unv, 320, 16, 16, &font_m20, "°F");

  lv_obj_t *rw = make_row(list, 54);
  lv_obj_t *rwn = Llm(rw, 16, &font_b24, C_TEXT, "Wi-Fi");
  menu_val_wifi = Lrm(rw, -40, &font_m20, C_MUT, "—");
  row_pair_fit(rwn, menu_val_wifi, 320, 16, 40, &font_m20, "—");
  row_chev(rw);
  lv_obj_add_event_cb(rw, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_WIFI);

  menu_row1(list, "Statistics", SCR_STATS);
  menu_row1(list, "Voice", SCR_VOICE);
  menu_row1(list, "Doorbell", SCR_DOOR);
  menu_row1(list, "About", SCR_ABOUT);

  Lfootnote(list,
      "With PIN on, after a minute idle the panel asks for the code before the main screen. Touch sounds come alive with the speaker.");
  make_bottom_bar(scr, 3);
}

/* ================= ABOUT ================= */
static void build_about(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_ABOUT] = scr;
  style_screen_grad(scr);
  make_menu_header(scr, "About", true);
  lv_obj_t *list = make_list(scr);
  struct R { const char *name; lv_obj_t **val; const char *init; };
  R rs[9] = {
    {"Panel", nullptr, "LovyanGFX · panel 1.0"},
    {"Panel firmware", &about_ver, "panel-fw 1.0"},
    {"Ion thermostat", nullptr, "SYST0101CW · v4.79"},
    {"Furnace", nullptr, "Heil G80 · bus 0x44"},
    {"Outdoor unit", nullptr, "Heil HVA9 · bus 0x53"},
    {"Panel IP", &about_ip, "—"},
    {"Uptime", &about_up, "—"},
    {"Ion bus", nullptr, "not connected (bench)"},
    {"Data", nullptr, "are not sent anywhere"},
  };
  static const char *worst[9] = {
    "LovyanGFX · panel 1.0", "panel-fw 1.0", "SYST0101CW · v4.79",
    "Heil G80 · bus 0x44", "Heil HVA9 · bus 0x53", "—", "99 d 23 h",
    "not connected (bench)", "are not sent anywhere"
  };
  for (int i = 0; i < 9; i++) {
    lv_obj_t *r = lv_obj_create(list);
    lv_obj_set_width(r, lv_pct(100)); lv_obj_set_height(r, 50); lv_obj_set_flex_grow(r, 0);
    style_rowbtn(r, DIVIDER);
    lv_obj_set_scrollable(r, false);
    lv_obj_t *nm = Llm(r, 16, &font_b24, C_TEXT, rs[i].name);
    lv_obj_t *v = Lrm(r, -16, &font_m20, C_MUT, rs[i].init);
    row_pair_fit(nm, v, 320, 16, 16, &font_m20, worst[i]);
    if (rs[i].val) *rs[i].val = v;
  }
  make_bottom_bar(scr, -1);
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
  static const char *worst[4] = {"99999 min", "99999 min", "99999 min", "99999"};
  for (int i = 0; i < 4; i++) {
    lv_obj_t *r = make_line_row(list, 50);
    lv_obj_t *nm = Llm(r, 16, &font_b24, C_TEXT, rs[i].name);
    *rs[i].val = Lrm(r, -16, &font_m20, C_MUT, rs[i].init);
    row_pair_fit(nm, *rs[i].val, 320, 16, 16, &font_m20, worst[i]);
  }
  Lfootnote(list,
      "Bench counters: a call is counted from room temperature against the setpoints. Full statistics — stages, CFM, run hours — arrive when the panel joins the bus.");
  make_bottom_bar(scr, -1);
}

/* ================= PIN =================
 * Dots are drawn circles: Nunito has no U+25CB/U+25CF glyphs.
 *
 * One screen, four jobs (S.pin_mode): 0 unlock, 1 verify the
 * current code (change flow from Settings), 2 enter the new code,
 * 3 repeat the new code. The code itself lives in Preferences
 * under its own key (main.cpp), factory default 1234, and is
 * changed in Settings -> Change PIN.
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
static void pin_change_cb(lv_event_t *e) {
  (void)e;
  S.pin_mode = 1;
  S.pin_buf[0] = 0;
  S.pin_new[0] = 0;
  S.pin_note = 0;
  refresh_ui(true);
  go(SCR_PIN);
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
          pin_code_save(S.pin_new);
          S.pin_new[0] = 0;
          S.pin_buf[0] = 0;
          S.pin_mode = 0;
          refresh_ui(true);
          go_back();   /* return to Settings via the stack, do not push PIN (B1) */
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
    go_back();                     /* back to Settings, do not push PIN (B1) */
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
  pin_title = LctrW(scr, 0, 16, 216, &font_b32, C_TEXT, "Enter PIN");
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
  lv_obj_t *n = LctrW(scr, 30, 262, 260, &font_18, C_MUT,
      g_mic_connected
          ? "The SPH0645 microphone is connected."
          : "The SPH0645 microphone and speaker are not connected yet. The screen comes alive at the voice stage.");
  lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
  make_bottom_bar(scr, 2);
}

/* ================= DOORBELL (preview, as the YAML) ================= */
static void build_door(void) {
  lv_obj_t *scr = lv_obj_create(NULL);
  g_scr[SCR_DOOR] = scr;
  style_screen_grad(scr);
  lv_obj_t *box = lv_obj_create(scr);
  lv_obj_set_size(box, 288, 190); lv_obj_set_pos(box, 16, 20);
  lv_obj_set_style_bg_color(box, lv_color_hex(0x1F1F1F), 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_radius(box, 12, 0);
  lv_obj_set_style_pad_all(box, 0, 0);
  lv_obj_set_scrollable(box, false);
  L(box, 12, 158, &font_18, C_MUT, "Door camera · snapshot");
  LctrW(scr, 0, 232, 320, &font_b24, C_TEXT, "Someone at the door");
  LctrW(scr, 0, 268, 320, &font_18, C_MUT, "No live video: snapshot on ring only");
  lv_obj_t *mute = mk_btn(scr);
  lv_obj_set_size(mute, 120, 44); lv_obj_set_pos(mute, 28, 330);
  style_pill(mute, 0x1668DC);
  Lctr(mute, &font_20, C_TEXT, "Mute");
  lv_obj_add_event_cb(mute, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_MAIN);
  lv_obj_t *main2 = mk_btn(scr);
  lv_obj_set_size(main2, 132, 44); lv_obj_set_pos(main2, 164, 330);
  style_pill(main2, 0x1668DC);
  Lctr(main2, &font_20, C_TEXT, "Main screen");
  lv_obj_add_event_cb(main2, nav_cb, LV_EVENT_CLICKED, (void *)(intptr_t)SCR_MAIN);
}

bool build_all_screens(void) {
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
    {SCR_DOOR, build_door},
  };
  for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
    steps[i].fn();
    if (!g_scr[steps[i].idx] || lv_obj_get_child_count(g_scr[steps[i].idx]) == 0) {
      Serial.printf("[panel-fw][FATAL] screen %s failed to build (allocation? / no children)\n",
                    kScrName[steps[i].idx]);
      return false;
    }
    Serial.printf("[panel-fw][cp] built %-10s heap %u\n",
                  kScrName[steps[i].idx], (unsigned)ESP.getFreeHeap());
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
  snprintf(b, sizeof(b), "%d", (int)v);
  lv_label_set_text(n->label, b);
}
static void num_show(NumAnim *n, int target, bool snap) {
  if (!n->label) return;
  if (snap || *n->disp == -999 || *n->disp == target) {
    lv_anim_delete(n, num_exec);
    *n->disp = target;
    char b[16];
    snprintf(b, sizeof(b), "%d", target);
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

/* ================= refresh_ui (port of the YAML script) =================
 * Same structure as the ESPHome script: a signature gate skips the
 * run when the active page and every input are unchanged (label
 * writes invalidate and would steal frames from scrolling), then
 * only the section for the active page executes. */
void refresh_ui(bool force) {
  char buf[256];
  float rtc = g_temp_c;
  bool sht_ok = !isnan(rtc) && rtc > -40.0f;
  float rtf = sht_ok ? rtc * 9.0f / 5.0f + 32.0f : 0.0f;
  float hum = g_hum;
  bool hum_ok = !isnan(hum);
  float luxv = g_lux;
  bool tsl_ok = g_tsl_ok && !isnan(luxv);
  int m = S.ui_mode;
  int eh = eff_heat();
  int ec = eff_cool();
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

  {
    static lv_obj_t *g_page = nullptr;
    static unsigned long g_sig = 0;
    static int g_age = 1000;
    unsigned long sig = 0;
    auto mix = [&sig](long v) { sig = sig * 131UL + (unsigned long)v; };
    mix((long)(rtf * 10.0f));
    /* An absent sensor contributes a fixed sentinel, never its
     * raw value: (long)(NaN) is undefined behavior and would make
     * the signature unstable (review F-01). rtf needs no guard —
     * it is already 0.0f when the SHT40 reading is invalid. */
    mix((hum_ok && isfinite(hum)) ? (long)(hum * 2.0f) : -1L);
    mix((tsl_ok && isfinite(luxv)) ? (long)(luxv / 10.0f) : -1L);
    mix(m); mix(eh); mix(ec); mix(S.fan_mode); mix(S.circ_min);
    mix(run_state + 1); mix(fan_running ? 1 : 0);
    mix(S.active_profile); mix(S.profiles_on); mix(S.vac_on);
    mix(S.vac_days); mix(S.vac_h); mix(S.vac_c);
    mix(S.home_h); mix(S.home_c); mix(S.away_h); mix(S.away_c);
    mix(S.sleep_h); mix(S.sleep_c);
    mix(S.day_h); mix(S.day_c); mix(S.eve_h); mix(S.eve_c);
    mix(S.night_h); mix(S.night_c);
    mix(S.ref_source); mix(S.prof_edit);
    mix((long)(S.filter_hours * 10.0f)); mix(S.wd_noheat); mix(S.wd_long);
    mix(S.alert_low); mix(S.alert_hum);
    mix(S.bright_auto); mix((long)(S.bright_man * 100.0f)); mix(S.night_mode);
    mix(S.snd_touch); mix(S.pin_enabled); mix(S.vol_pct);
    mix(S.stat_heat_min); mix(S.stat_cool_min); mix(S.stat_fan_min); mix(S.stat_cycles);
    mix((long)strlen(S.pin_buf)); mix(S.pin_note); mix(S.pin_mode);
    mix(pin_lock_seconds());   /* countdown ticks the PIN screen every second */
    mix(sht_ok ? 1 : 0); mix(hum_ok ? 1 : 0); mix(tsl_ok ? 1 : 0);
    mix((long)(g_uptime_s / 60));
    g_age++;
    if (!force && act == g_page && sig == g_sig && g_age < 30) return;
    g_page = act; g_sig = sig; g_age = 0;
  }

  /* ---------- hub bar temperature circles (every hub page) ---------- */
  {
    static char last_bar[8] = "";
    char tb[8];
    if (sht_ok) snprintf(tb, sizeof(tb), "%.0f", rtf);
    else snprintf(tb, sizeof(tb), "--");
    if (strcmp(tb, last_bar) != 0) {
      snprintf(last_bar, sizeof(last_bar), "%s", tb);
      for (int i = 0; i < bar_temp_count; i++) lv_label_set_text(bar_temp_lbls[i], tb);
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
        lv_obj_set_style_border_color(bar_ring_objs[i], run_col, 0);
        lv_obj_set_style_text_color(bar_temp_lbls[i], run_col, 0);
      }
      if (bar_page_active[i] != 1) {
        for (int k = 0; k < 5; k++) {
          if (bar_fan_objs[i][k]) lv_obj_set_style_line_color(bar_fan_objs[i][k], fan_col, 0);
        }
      }
    }
  }

  if (act == g_scr[SCR_MAIN] || act == g_scr[SCR_STANDBY]) {
    /* ---------- MAIN (ecobee frame: mode pill, humidity, big number) ---------- */
    lv_label_set_text(lbl_mode_pill, mode_en[m]);   /* pill size is fixed at build; only the word changes */
    { /* pill colors follow the mode (owner spec 2026-12-07):
       * Heat = heat orange, Cool = bright cool blue (C_COOL,
       * the cool-state color — not the darker chrome accent),
       * Off = white, border and text alike. Auto keeps white
       * text and the two-tone outline built into the pill (left
       * half C_COOL, right half orange); the native border
       * steps aside (width 0) while the halves are shown. */
      lv_color_t pc = (m == 1) ? C_HEAT : (m == 2) ? C_COOL : C_TEXT;
      bool auto_mode = (m == 3);
      lv_obj_set_style_border_width(mode_pill_btn, auto_mode ? 0 : 2, 0);
      if (!auto_mode) lv_obj_set_style_border_color(mode_pill_btn, pc, 0);
      lv_obj_set_style_text_color(lbl_mode_pill, pc, 0);
      lv_obj_set_hidden(mode_pill_half_l, !auto_mode);
      lv_obj_set_hidden(mode_pill_half_r, !auto_mode);
    }
    if (hum_ok) snprintf(buf, sizeof(buf), "%.0f%%", hum);
    else snprintf(buf, sizeof(buf), "--%%");
    lv_label_set_text(lbl_hum, buf);
    if (sht_ok) snprintf(buf, sizeof(buf), "%.0f", rtf);
    else snprintf(buf, sizeof(buf), "--");
    lv_label_set_text(lbl_big, buf);
    lv_label_set_text(sb_big, buf);
    {
      /* setpoint pill: hidden in Off; mode accent otherwise */
      if (m == 0) {
        lv_obj_set_hidden(sp_pill, true);
      } else {
        lv_obj_set_hidden(sp_pill, false);
        lv_color_t acc = (m == 1) ? C_HEAT : (m == 2) ? C_COOL : C_TEXT;
        lv_obj_set_style_border_color(sp_pill, acc, LV_PART_MAIN);
        lv_obj_set_style_text_color(sp_val, acc, LV_PART_MAIN);
        if (m == 1) {
          lv_obj_set_style_text_color(sp_icon, C_HEAT, LV_PART_MAIN);
          lv_label_set_text(sp_icon, "\uE80E");
          lv_obj_set_hidden(sp_icon, false);
          lv_obj_align(sp_val, LV_ALIGN_CENTER, 12, 0);
          snprintf(buf, sizeof(buf), "%d", eh);
        } else if (m == 2) {
          lv_obj_set_style_text_color(sp_icon, C_COOL, LV_PART_MAIN);
          lv_label_set_text(sp_icon, "\uE3AC");
          lv_obj_set_hidden(sp_icon, false);
          lv_obj_align(sp_val, LV_ALIGN_CENTER, 12, 0);
          snprintf(buf, sizeof(buf), "%d", ec);
        } else {
          lv_obj_set_hidden(sp_icon, true);
          lv_obj_align(sp_val, LV_ALIGN_CENTER, 0, 0);
          snprintf(buf, sizeof(buf), "%d–%d", eh, ec);
        }
        lv_label_set_text(sp_val, buf);
      }
      static const int mvals[4] = {1, 2, 3, 0}; /* rows: Heat Cool Auto Off */
      picker_mark(&pk_main_mode, mvals, m);
    }
  }
  if (act == g_scr[SCR_STANDBY]) {
    /* ---------- STANDBY (clock lines stay placeholders: no clock in this build) ---------- */
    if (sht_ok) snprintf(buf, sizeof(buf), "%s · %.0f", mode_sb[m], rtf);
    else snprintf(buf, sizeof(buf), "%s", mode_sb[m]);
    lv_label_set_text(sb_mode, buf);
  }
  if (act == g_scr[SCR_ADJUST]) {
    /* ---------- ADJUST ---------- */
    static int last_adj_m = -1;
    bool snap = (m != last_adj_m);
    last_adj_m = m;
    if (m == 3) {
      lv_obj_set_hidden(adj_single, true);
      lv_obj_set_hidden(adj_dual, false);
      num_show(&na_h, eh, snap);
      num_show(&na_c, ec, snap);
    } else {
      lv_obj_set_hidden(adj_single, false);
      lv_obj_set_hidden(adj_dual, true);
      num_show(&na_val, (m == 2) ? ec : eh, snap);
      lv_color_t acc = (m == 2) ? C_COOL : C_HEAT;
      lv_obj_set_style_border_color(adj_m_btn, acc, LV_PART_MAIN);
      lv_obj_set_style_border_color(adj_p_btn, acc, LV_PART_MAIN);
    }
    lv_label_set_text(adj_note, S.vac_on ? "Vacation setpoint" : "Hold until I change it manually");
  }
  if (act == g_scr[SCR_SYSTEM]) {
    /* ---------- SYSTEM (ecobee frame) ---------- */
    lv_label_set_text(sys_mode_val, mode_en[m]);
    lv_label_set_text(sys_com_val, S.vac_on ? "Vacation" : prof_names[S.active_profile]);
    {
      static const int mvals[4] = {1, 2, 3, 0}; /* rows: Heat Cool Auto Off */
      picker_mark(&pk_sys_mode, mvals, m);
      static const int cvals[4] = {0, 1, 2, 3}; /* Home Away Sleep Manual */
      picker_mark(&pk_sys_com, cvals, S.vac_on ? -1 : S.active_profile);
    }
    uint32_t sc = 0x1668DC;
    if (!sht_ok) { snprintf(buf, sizeof(buf), "Wall sensor not responding"); sc = 0xFF6B6B; }
    else if (m == 0) { snprintf(buf, sizeof(buf), "No Equipment Running"); }
    else if (m == 1) { snprintf(buf, sizeof(buf), rtf < eh - 0.2f ? "Heating to %d" : "Holding %d", eh); }
    else if (m == 2) { snprintf(buf, sizeof(buf), rtf > ec + 0.2f ? "Cooling to %d" : "Holding %d", ec); }
    else { snprintf(buf, sizeof(buf), "Auto · heat %d · cool %d", eh, ec); }
    lv_label_set_text(sys_status, buf);
    lv_obj_set_style_text_color(sys_status, lv_color_hex(sc), LV_PART_MAIN);
  }
  if (act == g_scr[SCR_FAN]) {
    /* ---------- FAN (segment Auto/On + circulation) ---------- */
    for (int i = 0; i < 2; i++) {
      bool sel = (i == 0) ? (S.fan_mode == 0) : (S.fan_mode != 0);
      lv_obj_set_style_bg_color(fan_seg_btn[i], lv_color_hex(SEL_LIGHT), LV_PART_MAIN);
      lv_obj_set_style_bg_opa(fan_seg_btn[i], sel ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
      lv_obj_set_style_text_color(fan_seg_lbl[i], sel ? lv_color_hex(ON_LIGHT) : C_TEXT, LV_PART_MAIN);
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
    lv_label_set_text(fan_note, buf);
    snprintf(buf, sizeof(buf), "%d min / hr", S.circ_min);
    lv_label_set_text(fan_circ_val, buf);
    static const int cvals[7] = {0, 5, 10, 15, 20, 25, 30};
    picker_mark(&pk_fan_circ, cvals, S.circ_min);
  }
  if (act == g_scr[SCR_SCHEDULE] || act == g_scr[SCR_PROFEDIT]) {
    /* ---------- SCHEDULE + PROFILE EDITOR ---------- */
    snprintf(buf, sizeof(buf), "Night · 0:00–10:00 · %d° / %d°", S.night_h, S.night_c);
    lv_label_set_text(sch_night, buf);
    snprintf(buf, sizeof(buf), "Day · 10:00–17:30 · %d° / %d°", S.day_h, S.day_c);
    lv_label_set_text(sch_day, buf);
    snprintf(buf, sizeof(buf), "Evening · 17:30–24:00 · %d° / %d°", S.eve_h, S.eve_c);
    lv_label_set_text(sch_eve, buf);
    /* "today" highlight needs a clock — kTimeValid is false, skipped. */
    {
      static const char *pn[3] = {"Day", "Evening", "Night"};
      int ph = (S.prof_edit == 0) ? S.day_h : (S.prof_edit == 1) ? S.eve_h : S.night_h;
      int pc = (S.prof_edit == 0) ? S.day_c : (S.prof_edit == 1) ? S.eve_c : S.night_c;
      lv_label_set_text(pe_title, pn[S.prof_edit]);
      snprintf(buf, sizeof(buf), "%d°", ph); lv_label_set_text(pe_h_val, buf);
      snprintf(buf, sizeof(buf), "%d°", pc); lv_label_set_text(pe_c_val, buf);
    }
  }
  if (act == g_scr[SCR_COMFORT] || act == g_scr[SCR_MENU]) {
    /* ---------- COMFORT (+ menu sub-lines) ---------- */
    {
      snprintf(buf, sizeof(buf), "HVAC Mode: %s", mode_en[m]);
      lv_label_set_text(menu_val_system, buf);
      snprintf(buf, sizeof(buf), "Active: %s", S.vac_on ? "Vacation" : prof_names[S.active_profile]);
      lv_label_set_text(menu_val_comfort, buf);
    }
    snprintf(buf, sizeof(buf), "%d° / %d°", S.home_h, S.home_c);
    lv_label_set_text(com_t_home, buf);
    snprintf(buf, sizeof(buf), "%d° / %d°", S.away_h, S.away_c);
    lv_label_set_text(com_t_away, buf);
    snprintf(buf, sizeof(buf), "%d° / %d°", S.sleep_h, S.sleep_c);
    lv_label_set_text(com_t_sleep, buf);
    snprintf(buf, sizeof(buf), "Now: %s", S.vac_on ? "Vacation" : prof_names[S.active_profile]);
    lv_label_set_text(com_active, buf);
    for (int i = 0; i < 3; i++) {
      bool on = (!S.vac_on && S.active_profile == i);
      lv_obj_set_style_border_color(com_cards[i], lv_color_hex(on ? 0x1668DC : CARD_BD), LV_PART_MAIN);
      lv_obj_set_style_border_width(com_cards[i], on ? 2 : 1, LV_PART_MAIN);
    }
  }
  if (act == g_scr[SCR_SENSORS]) {
    /* ---------- SENSORS ---------- */
    if (sht_ok) {
      snprintf(buf, sizeof(buf), "%.1f°", rtf);
      lv_label_set_text(sen_v_wall, buf);
      lv_label_set_text(sen_v_avg, buf);
    } else {
      lv_label_set_text(sen_v_wall, "no signal");
      lv_label_set_text(sen_v_avg, "no signal");
    }
    for (int i = 0; i < 4; i++) {
      if (S.ref_source == i) lv_obj_set_hidden(sen_chks[i], false);
      else lv_obj_set_hidden(sen_chks[i], true);
    }
  }
  if (act == g_scr[SCR_VACATION]) {
    /* ---------- VACATION ---------- */
    snprintf(buf, sizeof(buf), "%d", S.vac_days); lv_label_set_text(lbl_vac_days, buf);
    snprintf(buf, sizeof(buf), "%d°", S.vac_h); lv_label_set_text(lbl_vac_h, buf);
    snprintf(buf, sizeof(buf), "%d°", S.vac_c); lv_label_set_text(lbl_vac_c, buf);
  }
  if (act == g_scr[SCR_REMINDERS] || act == g_scr[SCR_MENU]) {
    /* ---------- REMINDERS ---------- */
    snprintf(buf, sizeof(buf), "%d of 1000 h", (int)S.filter_hours);
    lv_label_set_text(lbl_filter_val, buf);
    lv_bar_set_value(bar_filter, (int)S.filter_hours, LV_ANIM_OFF);
    snprintf(buf, sizeof(buf), "%d", S.wd_noheat); lv_label_set_text(lbl_wd_noheat, buf);
    snprintf(buf, sizeof(buf), "%d", S.wd_long); lv_label_set_text(lbl_wd_long, buf);
    snprintf(buf, sizeof(buf), "%d°", S.alert_low); lv_label_set_text(lbl_alert_low, buf);
    snprintf(buf, sizeof(buf), "%d%%", S.alert_hum); lv_label_set_text(lbl_alert_hum, buf);
  }
  if (act == g_scr[SCR_BRIGHTNESS] || act == g_scr[SCR_VOLUME] || act == g_scr[SCR_MENU]) {
    /* ---------- BRIGHTNESS / VOLUME ---------- */
    if (tsl_ok) { snprintf(buf, sizeof(buf), "Now: %.0f lx", luxv); lv_label_set_text(lbl_lux_val, buf); }
    else lv_label_set_text(lbl_lux_val, "Light sensor not connected");
    /* rounded percent: bright_man is a float fraction and the
     * plain (int) cast shows 69 for a stored 70 (0.7f * 100 is
     * just under 70); the stepper label and the Settings value
     * are the same number and must agree */
    int bright_pct = (int)(S.bright_man * 100.0f + 0.5f);
    if (S.bright_auto) snprintf(buf, sizeof(buf), "Auto");
    else snprintf(buf, sizeof(buf), "%d%%", bright_pct);
    lv_label_set_text(set_val_bright, buf);
    snprintf(buf, sizeof(buf), "%d", bright_pct);
    lv_label_set_text(lbl_bright_val, buf);
    snprintf(buf, sizeof(buf), "%d%%", S.vol_pct);
    lv_label_set_text(set_val_vol, buf);
    snprintf(buf, sizeof(buf), "%d", S.vol_pct);
    lv_label_set_text(lbl_vol_val, buf);
  }
  if (act == g_scr[SCR_WIFI] || act == g_scr[SCR_ABOUT] || act == g_scr[SCR_MENU]) {
    /* ---------- WI-FI / ABOUT (no radio in this build) ---------- */
    lv_label_set_text(lbl_wifi_status, "Not used");
    lv_label_set_text(lbl_wifi_ssid, "—");
    lv_label_set_text(menu_val_wifi, "—");
    lv_label_set_text(lbl_wifi_ip, "—");
    lv_label_set_text(lbl_wifi_sig, "—");
    lv_label_set_text(about_ip, "—");
    lv_label_set_text(about_ver, "panel-fw 1.0");
    {
      uint32_t s = g_uptime_s;
      if (s >= 86400) snprintf(buf, sizeof(buf), "%lu d %lu h", s / 86400, (s % 86400) / 3600);
      else if (s >= 3600) snprintf(buf, sizeof(buf), "%lu h %lu min", s / 3600, (s % 3600) / 60);
      else snprintf(buf, sizeof(buf), "%lu min", s / 60);
      lv_label_set_text(about_up, buf);
    }
  }
  if (act == g_scr[SCR_STATS]) {
    /* ---------- STATS ---------- */
    snprintf(buf, sizeof(buf), "%d min", S.stat_heat_min); lv_label_set_text(st_heat, buf);
    snprintf(buf, sizeof(buf), "%d min", S.stat_cool_min); lv_label_set_text(st_cool, buf);
    snprintf(buf, sizeof(buf), "%d min", S.stat_fan_min); lv_label_set_text(st_fan, buf);
    snprintf(buf, sizeof(buf), "%d", S.stat_cycles); lv_label_set_text(st_cyc, buf);
  }
  if (act == g_scr[SCR_SCHEDULE] || act == g_scr[SCR_VACATION] || act == g_scr[SCR_SETTINGS] || act == g_scr[SCR_BRIGHTNESS]) {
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
      if (on) lv_obj_add_state(tgs[i].btn, LV_STATE_CHECKED);
      else lv_obj_remove_state(tgs[i].btn, LV_STATE_CHECKED);
      lv_label_set_text(tgs[i].lbl, on ? "On" : "Off");
    }
  }
  if (act == g_scr[SCR_PIN]) {
    /* ---------- PIN: title by flow step, dots, message ---------- */
    static const char *pin_titles[4] = {
      "Enter PIN", "Current PIN", "New PIN", "Repeat new PIN"
    };
    lv_label_set_text(pin_title, pin_titles[S.pin_mode & 3]);
    int len = (int)strlen(S.pin_buf);
    for (int i = 0; i < 4; i++) {
      lv_obj_set_style_bg_opa(pin_dots_c[i], (i < len) ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
    long lock_s = pin_lock_seconds();
    if (lock_s > 0) {
      snprintf(buf, sizeof(buf), "Locked — try again in %ld s", lock_s);
      lv_label_set_text(pin_msg, buf);
      lv_obj_set_hidden(pin_msg, false);
    } else if (S.pin_note == 1) {
      lv_label_set_text(pin_msg, "Wrong PIN");
      lv_obj_set_hidden(pin_msg, false);
    } else if (S.pin_note == 2) {
      lv_label_set_text(pin_msg, "PINs do not match");
      lv_obj_set_hidden(pin_msg, false);
    } else {
      lv_obj_set_hidden(pin_msg, true);
    }
  }
}
