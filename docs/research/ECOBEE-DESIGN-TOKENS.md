# ecobee NEW UI — design tokens (research 2026-12-04)

> **⚠ CORRECTION 2026-12-04 (owner, definitive): THE BACKGROUND IS
> BLACK. The blue background was an artifact of the owner's phone
> night-mode photo processing — night shots pulled the black screen
> toward blue, and every blue-derived token below (bg gradient,
> panel, divider, selection, blue-tinted grays) was built on that
> artifact. The owner confirmed in daylight and sent a daylight
> photo (screen: black background, white digits, white weather
> icon). Measurements on daylight sources: official renders
> `lite_front.png` and `support_homescreen.png` — screen background
> is pure `#000000` (dark-pixel median exactly 0,0,0; 86–94% of
> pixels). Accent blue re-measured on the official `pdp_closeup`
> render: modal cluster `#1666DC`, area median `#156AE6` → adopted
> `#1668DC`. Neutral darks from official renders: panels
> `#1F1F1F`, hairlines `#2A2A2A`–`#363636`. The STRUCTURE and
> COMPOSITION taken from the owner's night photos (top row, menu,
> pills, geometry, typography) remain VALID — only the background
> color and its derivatives were wrong. The two audit blocks below
> are kept for the record; their color conclusions are superseded
> by this correction, their per-screen source journal stands.**

> **DAYLIGHT-SOURCE AUDIT 2026-12-04 (second pass, owner's demand:
> colors from DAY web photos, not his night photos).** Every source
> named in the assignment was fetched and its IMAGES inspected
> (files in `ecobee-web-2026-12-04/`): The Verge 2022 review photos
> (Dan Seifert) + its text mirror, support.ecobee.com "Get to know
> your Smart Thermostat" diagrams, manuals.plus Installation/
> Features Guide diagrams, 9to5Mac 2022 hands-on + 2025 Essential,
> Android Central 2022 (Chris Wedel), the CURRENT ecobee.com PDP
> renders for Premium (incl. the "Wirecutter 2026" hero) and the
> new Smart Thermostat Lite, AppleInsider, Tom's Guide, CGMagazine,
> TechGadgetsFinder (2024-07, EXIF-dated daylight), Best Buy UGC
> photos, a real-estate listing photo, lorenzphac.com (2025-07),
> moyens.net, YouTube/Reddit searches. **Result: every one of them
> shows the 2022 UI (near-black background, weather/snowflake top
> row, setpoint bubble/slider) — including ecobee's own current
> PDP. NO daylight or official image of the blue "new design" (gear
> + mode pill + eco orb top row, icon-less menu) exists in these
> sources as of 2026-12-04.** The new design is an on-device
> rollout documented publicly only by the owner's photos. Per-screen
> journal: main — web refs are all 2022 UI (composition differs:
> bubble/slider, not pill); menu — lorenz/moyens photos are 2022 UI
> (left icons, black bg); System — BestBuy/TechGadgets daylight
> photos are 2022 UI (pills side-by-side, 5-icon bar). Therefore the
> fitted tokens below (bright-core method on the owner's photos)
> REMAIN the color source of record; web cross-checks that DO
> exist agree in family: accent cyan from official renders
> (Lite cooling render snowflake/bubble median `#0896B6` — darker
> because it samples thin strokes over black; PDP close-up cyan
> cluster `#156AE6`) brackets our brighter `#2DB3F5` from above/
> below as expected for full-area vs stroke sampling; heat orange
> from the official Lite heating render pill median `#C24C19`
> (small orange text strokes over black) vs our `#F58220` — same
> family, ours is the full-saturation value. If ecobee publishes
> new-design imagery later, re-measure then; do NOT re-derive from
> the night photos by a different statistic and call it daylight.


Object: the NEW on-device interface of ecobee Smart Thermostat Premium —
the one on the owner's photos (`ecobee-ref-2026-12-03/`, menu item
"Meet our new design"). The 2022 launch UI on ecobee.com renders is a
DIFFERENT (older) design: black background, edge ring. Where web and
photo disagree, the owner's photos win — they are the new design.

Every token below carries its source or its measurement method.
Camera photos were taken in a dark room; the camera blooms bright
elements and compresses levels, so photo-derived values are anchored
on the text white (measured median #F7FEFF ≈ clip → true #FFFFFF)
and reported as medians over many pixels, not single-pixel picks.

## Colors

> **REVISED 2026-12-04 (fitting pass, owner feedback: "the render
> background differs from ecobee"). SUPERSEDED the same day by the
> correction banner at the top of this file: the blue itself was
> the artifact; the background is black.** The first-pass background stops
> (`#07349E` → `#051758`) were medians over the whole photo frame and
> came out too dark and too contrasty — the dark room dragged the
> lower stop down (on the old render the blue channel fell 44%
> top→bottom; the real screen is bright and nearly even). Corrected
> method: only CLEAN background bands (manually verified free of
> text, icons and bezel glare), median over the central 64% of the
> band; stops taken from the BRIGHT core (p70 of the band) at the
> vertical positions where the gradient must pass — the owner's own
> words fix the character: a living royal blue everywhere, gradient
> barely noticeable, slightly lighter at the top. New stops:
> **top `#0C3DB0`, bottom `#092C86`** (B falls only ~24%). Derived
> panel/selection/card/toggle/dim tokens were re-stepped on the new
> base. Verified closed-loop: the fitted renders were sampled with
> PIL — every band (top/upper/center/lower/bottom) matches the
> linear gradient of the new stops within ±1 per channel.

| Token | Value | Evidence |
|---|---|---|
| **background (ALL screens)** | **`#000000` flat, no gradient** | **CORRECTED 2026-12-04: official daylight renders `lite_front.png` / `support_homescreen.png` — dark-pixel median exactly `#000000`; owner's daylight photo — black screen, white digits. The blue values below the line are RETRACTED (night-processing artifact)** |
| panel fill (dropdowns, cards) | `#1F1F1F` | official `lite_front` render, neutral-dark band (18–40) median `#1F1F1F`; PIN keypad box uses the same |
| divider / hairline | `#2E2E2E` | official renders' neutral bands: `#2A2A2A` (lite_front 40–70 band) to `#363636` (pdp_control); adopted mid `#2E2E2E`. Card borders `#333333` |
| accent blue (ex-"cyan") | `#1668DC` | official `pdp_closeup` render: blue modal cluster `#1666DC`/`#1869E2`, area median `#156AE6` → adopted `#1668DC`. Carries: cool mode, menu sub-lines ("HVAC Mode: …"), humidity, bottom-bar icons, pill outlines, toggle-on, check marks, steppers |
| text primary | `#FFFFFF` | unchanged (owner photos + all renders) |
| text muted | `#B5B5B5` | neutral light gray on black (was blue-tinted `#A9C6F5` — retracted with the blue base) |
| text dim | `#808080` | neutral gray on black (was `#84A9DE` — retracted) |
| heat accent | `#F58220` | kept: full-saturation heating orange; official Lite render strokes over black measure `#C24C19`/`#BA4919` (thin strokes + AA over black darken the sample) — same family |
| cool accent | `#1668DC` | = accent blue |
| selection fill (dropdown rows) | `#0D2D57` | derived: dark tint of the accent blue on black |
| toggle off / border | `#2A2A2A` / `#484848` | neutral grays from the official renders' bands |
| standby background | `#000000` | = background (was near-black blue `#04070F` — retracted) |
| eco orb gradient | `#3E8FE8` → `#35D0A0` | top stop re-based to a light tint of the accent blue; teal-green lower half as measured on the owner's photo (orb pixels: bright cluster `#10ADF3`, teal lower half) |
| schedule bands | Night `#14406E`, Day `#1668DC`, Evening `#C77414` | re-based on black: night = deep desaturated blue, day = accent, evening = heating-orange family |
| ~~bg gradient top `#0C3DB0` / bottom `#092C86`~~ | — | RETRACTED 2026-12-04: night-photo artifact (see correction banner). Earlier `#07349E`→`#051758` likewise retracted |

## Typography — font: **Nunito** (Google Fonts, OFL)

ecobee's own faces are proprietary and not obtainable: the website
uses Tiempos (headings) + Bastion (body) per uizze.com's measurement
of ecobee.com; the device face is a rounded humanist sans of the
same family character. Free-match selection was done by rendering
the digits "73" in candidate fonts and scoring mask IoU against the
digits cropped from the owner's `ecobee-main.jpg` (normalised
height, best width-scale search; the photo mask is bloom-thickened,
which favours Regular over Light in raw score — Nunito leads at
every weight):

| Font | IoU "7" | IoU "3" | Sum |
|---|---|---|---|
| **Nunito 400** | **0.744** | **0.702** | **1.446** |
| Roboto 400 (control) | 0.595 | 0.751 | 1.346 |
| Nunito 300 | 0.655 | 0.653 | 1.308 |
| Baloo 2 400 | 0.650 | 0.639 | 1.290 |
| Poppins 400 | 0.547 | 0.718 | 1.265 |
| Varela Round 400 | 0.577 | 0.621 | 1.197 |
| Nunito 800 | 0.544 | 0.537 | 1.081 |
| Comfortaa 300 | 0.502 | 0.494 | 0.996 |
| M PLUS Rounded 1c 400 | 0.604 | 0.380 | 0.985 |
| Quicksand 400 | 0.584 | 0.327 | 0.911 |
| Roboto Thin (previous build) | 0.249 | 0.438 | 0.686 |

Weights used (photo-matched roles):
- **300 Light** — the huge current-temperature digits (de-bloomed
  estimate: on the device the strokes are light; the photo's bloom
  is what pushes the raw IoU toward 400).
- **400 Regular** — body text, dropdown rows, notes.
- **700 Bold** — pill values, subtitles, secondary emphasis.
- **800 ExtraBold** — screen titles ("Main Menu"), row labels,
  detail-screen labels (the photos show a distinctly heavy label
  weight, heavier than the body).

Sizes on the original 540×540 display, scaled ×0.593 to our 320 px
width (measured from the photos: title cap-height ≈ 30/540, row
label ≈ 24/540 of screen width):
- huge temperature: 150 px Light (≈250 px on the original)
- standby temperature: 96 px Light
- screen title: 26 px ExtraBold; subtitle: 16 px Bold
- row label: 19 px ExtraBold; row value/sub-line: 16 px
- pill value: 20 px Bold; detail label: 19 px ExtraBold
- body/notes: 15–17 px Regular

## Geometry (our 320×480 portrait canvas)

- Side margin for row text: 16 px (photo: labels start ≈5% in).
- Header (menu section): X button 48×44 at (4, 6) → back to main;
  title centered, y=10; section subtitle centered, y=44.
- Bottom quick bar (menu section, from the photos): height 48,
  top hairline in divider color, 4 equal slots with cyan icons
  (24 px glyphs — fitted 2026-12-04, was 30); the current
  section's icon is white.
- Menu rows (fitted 2026-12-04 to the photo's row pitch ≈59 px):
  single-line 58 px, two-line 66 px; hairline divider under every
  row; chevron `>` at the right edge; a row's value line is accent
  cyan (e.g. "HVAC Mode: Off"). The list starts at y=128 — the
  photo's header zone is airy; first real row label sits ≈31%
  down the screen.
- Section header inside the menu list: 40 px, centered, muted.
- Pills (System screen, dropdowns): height 42, width 150 centered
  (fitted 2026-12-04 — the photo's pill is ≈138–150 px at our
  scale, not the wide 190 of the first pass), full-round radius,
  2 px accent-cyan outline, transparent fill, value at the LEFT
  with a chevron-down at the right inside the pill.
- Main-screen mode pill: height 28, white outline, text 16 px;
  width HUGS the word (Off 62 / Heat 74 / Cool 72 / Auto 74 px),
  centered on x=112.
- Big digits: Nunito 300 at 128 px, NO degree mark anywhere on
  the main/standby/adjust screens or in status lines (the photo's
  digits are bare; ° survives only in data rows — profiles,
  schedule, reminders).
- Top-row icons on main: drawn as thin outlines in code (the font
  glyphs are filled and too heavy): gear = outline cog 30 px,
  hamburger = three 19×3 bars, eco orb 28 px.
- Dropdown panels: radius 18, 2 px cyan border, panel fill,
  rows 46–48 px, selected row = selection fill + check mark.
- Setpoint pill on the main screen (Heat/Cool active): rounded
  outline in the mode accent with the target temperature inside,
  centered under the big digits — from the official renders of the
  device UI (squircle-outline pill under the big number).
- Stepper buttons (adjust): circular outline buttons in the mode
  accent (the device UI offers +/− icons next to the number —
  AppleInsider review of the Premium UI).

## Icons (where each appears; source)

| Icon | Where | Source |
|---|---|---|
| gear | main top-left → Settings; bottom bar slot 4 | owner main + menu photos |
| mode pill (text: Off/Heat/…) | main top row, 2nd | owner main photo ("OFF" pill) |
| eco orb (gradient sphere) | main top row, 3rd → eco+/Comfort | owner main photo; sampled gradient above |
| hamburger (3 lines) | main top-right → menu | owner main photo |
| droplet + "45%" | main, under the top row, cyan | owner main photo |
| X | menu screens, top-left | owner menu photos |
| chevron-right | every menu row | owner menu photo |
| chevron-down | inside System pills | owner system photo |
| temperature (thermostat glyph) | bottom bar slot 1 | owner menu photo (rounded-square temp icon) |
| fan (3-blade) | bottom bar slot 2; Fan screen | owner menu photo |
| microphone | bottom bar slot 3 | owner menu photo |
| snowflake | mode indicator for Cool (top row on the 2022 UI; mode accent in adjust) | official hero render (snowflake over the big digits) |
| flame | mode indicator for Heat | pair to the snowflake in ecobee's mode iconography |

## Screens & behaviour (beyond the 3 photos)

- Main, system idle/off: ONLY the top row, humidity, big digits
  (owner photo). Main, heating/cooling: a setpoint pill in the
  mode accent appears under the digits (official renders); the
  2022 UI also rings the screen edge orange/blue — our ST7796
  frame has no ring, the pill carries the accent instead.
- Adjust: tap the big number → adjustment view with +/− steppers
  (AppleInsider: "you can use the plus and minus icons"); the
  original also has a scroll wheel — not copied (see report).
- Menu tree (support.ecobee.com, multiple articles):
  Main Menu → **General** → System, eco+, Sensors, Schedule,
  **Settings** → Preferences, Installation Settings → Thresholds /
  Equipment / Test Equipment; plus Reminders, Vacation Mode,
  About. Our functions map onto the same shelves: General =
  System / Sensors / Schedule; everything else under Settings.
- System screen: owner photo — "System Mode" pill (Off), "Comfort
  Setting" pill (Home), cyan status line "No Equipment Running".
- Sleeping/idle: the device dims to a minimal screen (big digits,
  small mode line); no photo of the NEW design's idle screen was
  found — ours keeps the previous build's standby composition on
  the standby background token.

## Provenance

- Owner photos: `panel/ecobee-ref-2026-12-03/*.jpg` (PIL sampling,
  numpy medians, 2026-12-04).
- ecobee.com Smart Thermostat Premium PDP + Contentful renders
  (hero, "Rebuilt from the ground up" close-up) — 2022 UI evidence.
- AppleInsider, "ecobee Smart Thermostat Premium review" (2022):
  540×540 display, orange/blue heating/cooling ring, +/− adjust,
  humidity above the temperature.
- The Verge (via JazzVlog mirror), Premium & Enhanced review:
  scrollable temperature wheel replaced the old slider.
- support.ecobee.com: Auto Heat/Cool article (orange/blue
  setpoints; menu paths), AC Overcool article (menu tree),
  Threshold settings article.
- uizze.com/design/ecobee: website fonts Tiempos/Bastion
  (measured from ecobee.com, 2026-11-29).
