/* Converted fonts (lv_font_conv 1.5.3, bpp 4) — see src/fonts/.
 * Sources are REAL TTFs in tools/fonts/.
 *
 * Typeface: Nunito (Google Fonts, OFL) — chosen 2026-12-04 by
 * measured glyph match against the owner's ecobee (new UI):
 * rendered "73" mask IoU vs the photo crop scored Nunito 400
 * 1.446, best of 10 candidate families (Roboto Thin, the previous
 * build's face, scored 0.686). See panel/ECOBEE-DESIGN-TOKENS.md.
 * Weights: 300 Light (huge digits), 400 Regular (body),
 * 700 Bold (values/subtitles), 800 ExtraBold (titles/labels).
 * Nunito has NO U+25CB/U+25CF, so the PIN dots are drawn as
 * circles in ui.cpp, not font glyphs.
 *
 * CRITICAL: conversion MUST use --no-compress --no-prefilter.
 * lv_font_conv compresses glyph bitmaps by default
 * (.bitmap_format = 1); LVGL only decodes those when
 * LV_USE_FONT_COMPRESSED is enabled, which our lv_conf.h does not
 * do — with compressed fonts every glyph silently renders as
 * nothing (the 2026-12-03 "empty pills / empty dial" bug).
 * All fonts below are verified by decoding their bitmaps back to
 * letterforms (glyph table + shape checks + eyeballed sheets).
 *
 * Sizes: Regular 15/17/20, Bold 27, Light 40/96/128,
 * ExtraBold 19/26, Bold 16/20, Material Icons 30 (home E88A,
 * settings E8B8, menu E5D2, close E5CD, mic E31D, air EFD8,
 * snowflake E3AC, flame E80E) / 24 (bottom-bar icons) /
 * 56 (mic). Huge digits are 128 px since
 * the 2026-12-04 fitting pass: at 150 px "73" spanned 180 px,
 * the photo's digits span ~146 px of 320 (Nunito digit advance
 * is 0.600 em, so 128 px -> 154 px incl. bloom allowance).
 *
 * Icon cautions (all verified by bitmap decode, 2026-12-04):
 * E332 in this TTF is literally a toy car; E568 ("mode_fan") is an
 * edit-location pin; the font has no fan-blades glyph — EFD8 "air"
 * (wind streaks) is the fan slot. E625 is a CHAT BUBBLE in this
 * file, not a thermostat — do not use it. E3AC decodes as a
 * six-spoke asterisk that reads as a snowflake at UI sizes.
 * ALWAYS eyeball a new codepoint's decoded bitmap before shipping. */
#ifndef PANEL_FONTS_H
#define PANEL_FONTS_H

#include <lvgl.h>

extern const lv_font_t font_18;
extern const lv_font_t font_20;
extern const lv_font_t font_24;
extern const lv_font_t font_32;
extern const lv_font_t font_44;
extern const lv_font_t font_120;
extern const lv_font_t font_huge;
extern const lv_font_t font_b24;
extern const lv_font_t font_b32;
extern const lv_font_t font_m20;
extern const lv_font_t font_m24;
extern const lv_font_t font_icon;
extern const lv_font_t font_icon24;
extern const lv_font_t font_mic_big;

#endif /* PANEL_FONTS_H */
