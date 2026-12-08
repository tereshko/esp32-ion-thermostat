/* Theme: the SINGLE place that defines the palette and the
 * text-role scale (UI report 03, 2026-12-07, section 5: roles
 * instead of size-named fonts; section 4: one color = one
 * meaning). ui.cpp includes this header; helpers speak in roles
 * (F_BODY, F_VALUE, ...) and role colors (C_TEXT for primary
 * text, C_MUT for values / captions / inactive chrome).
 *
 * Palette by role (report 03 sections 4-5, adopted 2026-12-07):
 *   primary text (titles, row names)   #E8EAED  (17.4:1)
 *   values, captions, chevrons,
 *   inactive bar icons                 #A9ADB3  ( 9.3:1)
 *   heat state                         #F58220  ( 8.1:1)
 *   cold state                         #4DA3FF  ( 8.0:1)
 *   accent / chrome (selection,
 *   toggle ON, Voice mic)              #1668DC  ( 4.0:1 — kept
 *   as the ecobee accent for chrome only, never for state or
 *   body text)
 *   error                              #FF6B6B  (C_RED only) */
#ifndef PANEL_THEME_H
#define PANEL_THEME_H

#include <lvgl.h>
#include "fonts.h"

/* ================= colors (ECOBEE-DESIGN-TOKENS.md) ================= */
#define C_TEXT   lv_color_hex(0xE8EAED)   /* primary text: titles, row names
                                           * (report 03 section 5; was pure
                                           * white 0xFFFFFF, which the report
                                           * flags as too harsh at 21:1) */
#define C_MUT    lv_color_hex(0xA9ADB3)   /* value tone: row values, captions
                                           * and footnotes, chevrons,
                                           * inactive bar icons (report 03
                                           * sections 2/4/5; was 0xB5B5B5) */
#define C_DIM    lv_color_hex(0x808080)   /* faintest text: standby date,
                                           * schedule hint (not a role color) */
#define C_CYAN   lv_color_hex(0x1668DC)   /* ecobee accent blue: official pdp_closeup render,
                                           * modal cluster #1666DC / area median #156AE6
                                           * (2026-12-04 daylight pass). Name kept from the
                                           * cyan era; this is THE chrome accent:
                                           * selection, toggle ON, Voice mic,
                                           * menu current-value sub-lines. State
                                           * coloring NEVER uses it (C_COOL does). */
#define C_HEAT   lv_color_hex(0xF58220)   /* ecobee heating orange (full saturation;
                                           * official Lite render strokes over black: #C24C19) */
#define C_COOL_HEX 0x4DA3FF               /* cold-state blue as a raw hex, for the
                                           * uint32_t color parameters (stepper
                                           * ring helper) */
#define C_COOL   lv_color_hex(C_COOL_HEX) /* bright cool blue for cool-STATE coloring
                                           * only (UI report 2026-12-07: 8.0:1 on black,
                                           * on par with C_HEAT, where C_CYAN measures
                                           * 4.0:1). The chrome/selection accent stays
                                           * C_CYAN; only state sites use C_COOL. */
#define C_GREEN  lv_color_hex(0x7FD08A)
#define C_RED    lv_color_hex(0xFF6B6B)   /* errors only (report 03 section 4) */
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

/* ================= text roles (report 03 section 5) =================
 * F_CAPTION  18/400  footnotes, hints          (font_caption)
 * F_VALUE    22/500  row values                (font_value)
 * F_BODY     24/600  row names                 (font_body)
 * F_TITLE    28/700  screen titles             (font_title)
 * F_SET      40/700  setpoint digits (Adjust dual pair) (font_set)
 * F_TEMP    128/300  main temperature          (font_huge)
 * Display numerals outside these roles (standby clock, Weather,
 * the single Adjust value) keep their legacy light fonts. */
#define F_CAPTION (&font_caption)
#define F_VALUE   (&font_value)
#define F_BODY    (&font_body)
#define F_TITLE   (&font_title)
#define F_SET     (&font_set)
#define F_TEMP    (&font_huge)

#endif /* PANEL_THEME_H */
