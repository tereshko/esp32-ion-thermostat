/* lv_conf.h — panel full UI (LVGL 9).
 * Color settings are IDENTICAL to the panel-fw-test build, which
 * produced correct colors on the real panel. Anything not defined
 * here falls back to lv_conf_internal.h defaults. */
#ifndef LV_CONF_H
#define LV_CONF_H

/* Color: panel is RGB565, LovyanGFX flush swaps bytes like the official example.
 * LVGL 9.6 form: LV_COLOR_FORMAT_DEFAULT replaces the deprecated
 * LV_COLOR_DEPTH (16 == RGB565, bit-identical setting). */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565

/* Subpixel text (readability pass 2026-12-08): NOT enabled,
 * because the pinned LVGL 9.6.0 cannot do it. The LVGL 9.2
 * docs describe --lcd fonts + LV_SUBPX_BGR, but in this
 * 9.6.0 tree there is no LV_SUBPX_BGR anywhere (checked
 * lv_conf_template.h, Kconfig, lv_conf_internal.h) and
 * nothing in the renderer reads lv_font_t.subpx — the only
 * writers are the binfont/freetype/imgfont loaders. Verified
 * empirically on the host harness: a --lcd font_body renders
 * its glyphs smeared 3x wide (the fmt_txt path treats the
 * subpixel box_w as pixels). So the text fonts stay plain
 * grayscale-AA (bpp 8 since the C2/C3 pass, 2026-12-08); do
 * not regenerate them with --lcd and do not define
 * LV_SUBPX_BGR here — it would be a dead macro pretending to
 * a feature this LVGL does not have. Revisit if LVGL is ever
 * upgraded past the 9.4 font rework. */

/* Gradient dithering: LVGL 9.6 has no gradient dithering in the
 * software renderer; LV_DITHER_GRADIENT / LV_DITHER_ERROR_DIFFUSION
 * were LVGL 8 options and are deliberately not defined here. */

/* Display refresh + touch read period: LVGL creates BOTH the
 * display refresh timer (lv_display.c) and the indev read timer
 * (lv_indev.c) with LV_DEF_REFR_PERIOD, so this one define drives
 * both. Was the default 33 ms; 16 ms halves the worst-case wait
 * between a state change / touch report and the next handler pass.
 * (Perf pass 2026-12-06.) */
#define LV_DEF_REFR_PERIOD 16

/* Default theme: stays ON (D2 of the 2026-12-08 external
 * review proposed LV_USE_THEME_DEFAULT 0; it was tried behind
 * a pixel gate and REJECTED the same day). Measured on the
 * deterministic host render (frozen tick): with the theme off,
 * 16 of 18 screens are pixel-identical, but the Reminders
 * filter bar's track renders lighter (3,432 px — the theme
 * supplies bar styling the builder leans on) and the Fan
 * segment border AA shifts (38 px per frame). Not identity,
 * so the theme stays. The companion D1 change
 * (remove_style_all in style_plain_obj) failed harder and
 * independently: in LVGL 9 width/height ARE style properties,
 * so stripping "all" styles also strips sizes set before the
 * call, and every list screen collapsed (152,451 differing
 * pixels). Both reverted; do not retry without a frame-diff
 * gate. */

/* Memory: BOOT-LOOP FIX 2026-12-04, PSRAM FIX 2026-12-10.
 * The fitted build died in a backlight boot loop on the real
 * panel: with the builtin TLSF pool capped at LV_MEM_SIZE,
 * creating all screens with their hundreds of styled objects
 * could exhaust the pool mid-build; lv_obj_create then returns
 * NULL and the next style call on it panics -> reboot -> same
 * place. The first fix routed LVGL to C library malloc, but on
 * this ESP32-S3 Arduino build that still consumed internal DRAM:
 * the 2026-12-10 bench log showed screen construction taking
 * internal heap from 210,972 bytes to 1,488 bytes, leaving only
 * 6,504 bytes at UI-ready while ~8.27 MB of PSRAM sat free; a
 * Wi-Fi scan then panicked (LoadStoreAlignment). LVGL therefore
 * uses the custom core allocator in src/main.cpp, which allocates
 * from PSRAM first and falls back to internal RAM only if PSRAM
 * allocation fails. The display draw buffers are allocated
 * separately by main.cpp and remain internal DMA RAM. With
 * LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM the builtin pool size
 * (LV_MEM_SIZE) is not used, so it is not defined here. */
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CUSTOM
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

/* Fonts: built-in Montserrat carries the LVGL symbol glyphs
 * (chevrons, check, grid) in sizes 16/20/24. All text uses the
 * converted Nunito fonts in src/fonts (see include/fonts.h). */
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_DEFAULT &lv_font_montserrat_20

/* Tick source: lv_tick_set_cb(millis) once in setup() (the LVGL 9
 * runtime callback); loop() no longer advances the tick by hand
 * with lv_tick_inc(). */
#define LV_TICK_CUSTOM 0

/* Diagnostics (B4 closure, 2026-12-07): LVGL logging at WARN plus
 * the NULL / MALLOC / OBJ assert set, so a bad object or a failed
 * LVGL-side allocation surfaces in the serial log instead of
 * failing silently or corrupting state. LV_LOG_PRINTF stays 0:
 * bare printf is not the panel's log channel — setup() registers
 * a print callback that writes to Serial (see main.cpp). */
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#ifndef LV_USE_ASSERT_OBJ
#define LV_USE_ASSERT_OBJ 1
#endif

#endif /* LV_CONF_H */
