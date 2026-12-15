/* ============================================================
 * OWNER'S STANDING RULES (2026-12-08, amended by the owner
 * 2026-12-08/09): FROZEN FONT SET, STACKED ROWS, NO TICKER.
 *
 * The font inventory of this UI is FIXED and finite: the role
 * fonts (F_CAPTION / F_NOTE / F_VALUE / F_BODY / F_TITLE /
 * F_SET), the display numeral fonts, and the MSR icon set —
 * plus the legacy subsets already in src/fonts that existing
 * screens still reference. That set is CLOSED: no new fonts,
 * no one-off sizes, no per-screen typefaces. (F_NOTE was
 * added to the set by the owner himself, 2026-12-09.)
 *
 * Text roles (owner, as amended 2026-12-09):
 *   caption 18/400   short captions and hints (font_caption)
 *   note    16/400   wrapped explanatory footnotes and note
 *                    paragraphs (font_note) — the small print
 *   value   18/500   row values (font_value)
 *   body    22/600   row names (font_body)
 *   title   28/700   screen titles (font_title)
 *   set     40/700   setpoint digits (font_set)
 * plus the display numeral fonts and the MSR icon set.
 *
 * Row layout (owner, 2026-12-08/09 — the ecobee pattern):
 * list rows are TWO-LINE STACKED. The name sits on its own
 * line; the value or the control sits under it at full width.
 * Row text roles: F_BODY at 22 px (names), F_VALUE at 18 px
 * (values) — names at the size the owner picked from
 * side-by-side renders (variant A, 2026-12-09); values
 * dropped 20 -> 18 the same day, judged on the physical
 * panel. ONE exception to the stack (owner, 2026-12-09):
 * TOGGLE rows are SINGLE-LINE — label left, the On/Off pill
 * at the right on the same line. The two-line stack applies
 * to info values, menu status lines and stepper labels;
 * a lone pill under a label read as wasted height on the
 * bench.
 *
 * NO SCROLLING TEXT ANYWHERE (owner, 2026-12-09): no label in
 * this UI runs a ticker. Text fits by construction — stacked
 * rows give every line the full width, and a long value wraps
 * to a second line. The single sanctioned exception is the
 * Wi-Fi screen's network name, which is CLIPPED when it
 * overflows (owner, 2026-12-09). The 2026-12-08 "text scrolls"
 * rule is superseded: an endlessly scrolling label also
 * re-renders forever, and on the bench's marginal SPI wiring
 * that constant traffic is what made transfer glitches
 * visible (external review 2026-12-08).
 *
 * Sliders (owner, 2026-12-09, as consolidated the same day):
 * the no-sliders rule (2026-12-07) has exactly ONE slider —
 * the master Volume slider on the Settings -> Volume screen.
 * It spent a few hours on the Voice screen first; the owner
 * then consolidated all volume into Settings -> Volume (one
 * volume for every sound the panel makes), and the Voice
 * screen's slider was removed again. Every other adjustment
 * on this panel is steppers.
 *
 * Comfort coupling (owner, 2026-12-09): the DISPLAYED comfort
 * profile is DERIVED (see derived_profile() in ui.cpp) —
 * Vacation wins. A non-Auto mode derives Manual, which Home
 * hides when Off. In Auto the live pair is matched against the
 * stored profile pairs.
 * Picking a profile loads its pair and forces Auto. Picking
 * "Manual" in the comfort picker is the one explicit way to
 * LEAVE a profile without changing temperatures: it sets the
 * system mode to Off, which makes the derivation show Manual
 * until the user picks Heat/Cool (or a profile) himself.
 *
 * Everything else about the visuals stays frozen: palette,
 * icons and the non-row layouts do not change.
 * ============================================================ */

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

/* ================= colors (ECOBEE-DESIGN-TOKENS.md) =================
 * Readability pass 2026-12-08 (research lever 4): every value
 * below is snapped to the nearest color EXACTLY representable
 * in RGB565 — each channel rounded to the 5/6/5 grid and
 * re-expanded to 8 bits — so flat fills and AA edges land on
 * the framebuffer grid instead of being re-quantised by the
 * RGB565 conversion. The design values they came from are in
 * the header palette table above (e.g. C_TEXT designs as
 * #E8EAED, stored snapped as #E7EBEF; per-channel delta is
 * at most 3/255). */
#define C_TEXT   lv_color_hex(0xE7EBEF)   /* primary text: titles, row names
                                           * (report 03 section 5; was pure
                                           * white 0xFFFFFF, which the report
                                           * flags as too harsh at 21:1) */
#define C_MUT    lv_color_hex(0xADAEB5)   /* value tone: row values, captions
                                           * and footnotes, chevrons,
                                           * inactive bar icons (report 03
                                           * sections 2/4/5; was 0xB5B5B5) */
#define C_DIM    lv_color_hex(0x848284)   /* faintest text: standby date,
                                           * schedule hint (not a role color) */
#define C_CYAN_HEX 0x1869DE               /* accent as a raw hex, for the uint32_t
                                           * color parameters (style_pill) */
#define C_CYAN   lv_color_hex(C_CYAN_HEX) /* ecobee accent blue: official pdp_closeup render,
                                           * modal cluster #1666DC / area median #156AE6
                                           * (2026-12-04 daylight pass). Name kept from the
                                           * cyan era; this is THE chrome accent:
                                           * selection, toggle ON, Voice mic,
                                           * menu current-value sub-lines. State
                                           * coloring NEVER uses it (C_COOL does). */
#define C_HEAT_HEX 0xF78221               /* heat orange as a raw hex (style_pill,
                                           * stepper ring parameters) */
#define C_HEAT   lv_color_hex(C_HEAT_HEX) /* ecobee heating orange (full saturation;
                                           * official Lite render strokes over black: #C24C19) */
#define C_COOL_HEX 0x4AA2FF               /* cold-state blue as a raw hex, for the
                                           * uint32_t color parameters (stepper
                                           * ring helper) */
#define C_COOL   lv_color_hex(C_COOL_HEX) /* bright cool blue for cool-STATE coloring
                                           * only (UI report 2026-12-07: 8.0:1 on black,
                                           * on par with C_HEAT, where C_CYAN measures
                                           * 4.0:1). The chrome/selection accent stays
                                           * C_CYAN; only state sites use C_COOL. */
#define C_GREEN  lv_color_hex(0x7BCF8C)
#define C_RED_HEX 0xFF696B                /* error red as a raw hex */
#define C_RED    lv_color_hex(C_RED_HEX)  /* errors only (report 03 section 4) */
#define BG_TOP   0x000000                 /* BLACK — corrected 2026-12-04: the blue background
                                           * was an artifact of the owner's phone night-mode
                                           * processing of his photos. Official daylight renders
                                           * (lite_front, support_homescreen) measure the
                                           * screen background as pure #000000 */
#define BG_BOT   0x000000                 /* flat black, NO gradient (both stops #000) */
#define PANEL_BG 0x212021                 /* dropdowns / cards: neutral dark gray on black
                                           * (official lite_front render neutral band median) */
#define DIVIDER  0x312C31                 /* hairlines: neutral gray (renders: #2A2A2A-#363636) */
#define SEL_LIGHT 0xDEE7EF                /* ecobee selection fill: the picked row / active
                                           * hub tab / picked segment is a LIGHT card with
                                           * DARK text (owner photos: mode picker, fan
                                           * segment, bottom-bar "72" disc) */
#define ON_LIGHT 0x102439                 /* dark navy text/glyph on SEL_LIGHT */
#define CARD_BD  0x313431
#define TOG_OFF  0x292829
#define TOG_BD   0x4A494A
#define STANDBY_BG 0x000000

/* ================= text roles (report 03 section 5) =================
 * F_CAPTION  18/400  short captions, hints     (font_caption)
 * F_NOTE     16/400  wrapped footnotes / note paragraphs (font_note)
 * F_VALUE    18/500  row values                (font_value)
 * F_BODY     22/600  row names                 (font_body)
 * F_TITLE    28/700  screen titles             (font_title)
 * F_SET      40/700  setpoint digits (Adjust dual pair) (font_set)
 * F_TEMP    128/300  main temperature          (font_huge)
 * Display numerals outside these roles (standby clock, Weather,
 * the single Adjust value) keep their legacy light fonts. */
#define F_CAPTION (&font_caption)
#define F_NOTE    (&font_note)
#define F_VALUE   (&font_value)
#define F_BODY    (&font_body)
#define F_TITLE   (&font_title)
#define F_SET     (&font_set)
#define F_TEMP    (&font_huge)

#endif /* PANEL_THEME_H */
