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

/* Gradient dithering: gradients band visibly in RGB565;
 * error-diffusion dithering hides it. (The UI background itself
 * is flat black #000000, per the ecobee design tokens.) */
#define LV_DITHER_GRADIENT 1
#define LV_DITHER_ERROR_DIFFUSION 1

/* Memory: BOOT-LOOP FIX 2026-12-04. The fitted build died in a
 * backlight boot loop on the real panel: with the builtin TLSF
 * pool capped at LV_MEM_SIZE, creating all 23 screens with their
 * hundreds of styled objects could exhaust the pool mid-build;
 * lv_obj_create then returns NULL and the next style call on it
 * panics -> reboot -> same place. Route LVGL allocations to the
 * C library malloc instead (ESP32-S3 Arduino malloc is backed by
 * internal DRAM + 8 MB PSRAM), so there is no fixed pool wall.
 * With LV_USE_STDLIB_MALLOC == LV_STDLIB_CLIB the builtin pool
 * size (LV_MEM_SIZE) is not used, so it is not defined here. */
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

/* Fonts: built-in Montserrat carries the LVGL symbol glyphs
 * (chevrons, check, grid) in sizes 16/20/24. All text uses the
 * converted Nunito fonts in src/fonts (see include/fonts.h). */
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_DEFAULT &lv_font_montserrat_20

/* We drive the tick ourselves from loop() via lv_tick_inc() */
#define LV_TICK_CUSTOM 0

#endif /* LV_CONF_H */
