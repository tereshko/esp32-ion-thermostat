/* Converted fonts (lv_font_conv 1.5.3) — see src/fonts/.
 * Sources are REAL TTFs in tools/fonts/.
 * BPP split (readability pass 2026-12-08): the big display
 * numeral fonts (font_44, font_120, font_huge, font_set) are
 * bpp 8 for finer AA steps on large glyphs. The TEXT fonts
 * joined them at bpp 8 later the same day (C2/C3 of the
 * external review, owner-adopted), with an alpha-gamma remap
 * (a^0.85) applied by tools/fonts/font_gamma.py to restore
 * the drawn stroke weight that linear coverage quantization
 * thins out; regenerate them ONLY via tools/fonts/
 * build_fonts.sh. The display-numeral fonts keep linear
 * alpha (no gamma). Subpixel (--lcd) fonts were evaluated
 * and REJECTED: the pinned LVGL 9.6.0 has no subpixel path
 * for bitmap fonts (see lv_conf.h) and renders them garbled.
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
/* Material Symbols Rounded (Build 2, 2026-12-07): ONE icon set
 * for the chrome that used to mix the old Material Icons file
 * with hand-drawn lines. Variable font instanced at FILL 0,
 * GRAD 0, opsz 24, wght 500 (tools/fonts/
 * MaterialSymbolsRounded-500.ttf), subset at 28 px / bpp 4:
 * mic_off E02B, arrow_back_ios_new E2EA, mic E31D,
 * chevron_right E5CC, menu E5D2, home E88A, settings E8B8,
 * ac_unit EB3B, local_fire_department EF55, thermostat F076,
 * mode_fan F168. Every codepoint verified against the instanced
 * font's cmap AND by decoding the generated bitmaps back to
 * shapes. MSR glyphs sit optically centered in their em box
 * (ink bbox centers within 1 px of the label center), so labels
 * center the ink directly. The old font_icon/font_icon24 stay
 * in the tree for the glyphs not migrated (weather-era marks);
 * as of the UI-tails build the bar mic also rides font_msr, so
 * no code references the two legacy icon fonts. */
extern const lv_font_t font_msr;

/* Text role scale (Build 2, 2026-12-07): list/menu typography
 * no longer rides the size-named legacy fonts.
 *   font_caption  Nunito 400, 18 px — legacy role font; the
 *                 wrapped notes it used to carry moved to
 *                 font_note (owner, 2026-12-09)
 *   font_note     Nunito 400, 16 px — the F_NOTE role: wrapped
 *                 explanatory footnotes / note paragraphs
 *                 (Lwrap/Lfootnote and the centered notes),
 *                 added by the owner 2026-12-09 so the small
 *                 print reads as small print
 *   font_value    Nunito 500, 18 px — list-row values (the value
 *                 line of the stacked rows) and the menu rows'
 *                 current-value sub-lines
 *   font_body     Nunito 600, 22 px — list-row labels (the name
 *                 line of the stacked rows)
 *   font_title    Nunito 700, 28 px — screen titles (the header
 *                 helpers, plus the PIN screen's own title)
 *   font_set      Nunito 700, 40 px — the F_SET role (UI report
 *                 03 section 5): the Adjust dual setpoint digits.
 *                 Digit-only range plus '.' (build 28, Celsius
 *                 half-degree setpoints); font_44 stays
 *                 for the standby clock and Weather (not
 *                 setpoints); the single Adjust value and the
 *                 main temperature keep the 300-weight display
 *                 fonts (F_TEMP role).
 * 500/600 are instanced from the Nunito variable font
 * (tools/fonts/Nunito-500.ttf, Nunito-600.ttf); 400/700 are
 * the project statics. Same character range as the legacy
 * text fonts (0x20-0x7E + deg/middot/dashes/quotes/minus).
 * Big display numerals (font_44/font_120/font_huge) and
 * one-off labels outside the row/title/footnote helpers stay
 * on the legacy fonts by design. */
extern const lv_font_t font_caption;
extern const lv_font_t font_note;
extern const lv_font_t font_value;
extern const lv_font_t font_body;
extern const lv_font_t font_title;
extern const lv_font_t font_set;

#endif /* PANEL_FONTS_H */
