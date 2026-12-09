# ST7796 Readability vs. ecobee — Research Report

Read 2026-12-08. Flags: **[index]** = read via web index/fetch of the page itself; all sources below were read in full text, none only from snippets, except where noted. "Proven" = datasheet/official doc or multiple independent sources; "Practitioner" = single credible field report; "Folklore/inference" = labelled as such.

## Summary

Three premises in the mission need correcting before any lever is pulled, because they change where the gap actually is:

1. **The MSP3525/MSP3526 is sold as an IPS panel, not TN.** LCDWiki/QDtech's own page: "Screen Type: IPS", "IPS full view panel", driver listed as **ST7796U**, 320×480, pixel size 0.153 mm (≈166 ppi), brightness typ. 300 cd/m², white LED ×6, on-board level conversion. No contrast ratio is published anywhere in the spec. So the TN viewing-angle/gray-inversion explanation is probably *not* your main problem (clones/substitutions aside — you cannot verify the glass from the module label). Source: https://lcdwiki.com/3.5inch_IPS_SPI_Module_ST7796 **[index]**, and the QDtech spec PDF http://www.lcdwiki.com/res/MSP3525_MSP3526/MSP3525_MSP3526_Specification_EN_V1.0.pdf **[index]**.
2. **B4 = 0x02 is not column inversion.** LovyanGFX comments 0x01 as "1-dot inversion"; Zephyr's ST7796S binding lists the legal inversion modes in order as `column`, `1-dot`, `2-dot` (default `1-dot`). 0x00 = column, 0x01 = 1-dot, **0x02 = 2-dot**. The QDtech IPS init therefore moves you from 1-dot to 2-dot — *more* spatial flicker cancellation, not less. Source: https://docs.zephyrproject.org/latest/build/dts/api/bindings/display/sitronix%2Cst7796s.html **[index]**; LovyanGFX source below.
3. **LVGL does do subpixel anti-aliasing** — it is just off in your pipeline. Fonts generated with `--lcd` (3× horizontal resolution) plus `LV_SUBPX_BGR` if the channel order is BGR triple horizontal text resolution. LVGL 9.2 docs, "Subpixel rendering". Source: https://lvgl.io/docs/open/9.2/overview/font **[index]**.

The single most probable cause stack for "less crisp, grays rougher, subtle shimmer" is, in order: **(a)** you are running a generic gamma/VCOM/power tuning (LovyanGFX list0) on glass it was not tuned for — VCOM is 0x18 in LovyanGFX vs **0x21 in the vendor init for this exact module**, and VCOM error is *the* textbook cause of shimmer/flicker; **(b)** RGB565 framebuffer quantisation — every anti-aliased gray edge and every gray UI element is snapped to 5/6/5-bit steps, which an ecobee's 24-bit pipeline does not do; **(c)** font rasterisation limits (bpp 4 = only 16 alpha levels, no subpixel, rounded font at small sizes); **(d)** only then panel/PWM hardware. Note the comparison target matters: the previous-generation ecobee (SmartThermostat with Voice Control / ecobee4) is **3.5″ 320×480 — pixel-for-pixel identical to your panel** — so against that unit, ppi explains *nothing*; the difference is calibration, colour depth, font rendering and glass. The current Premium is 540×540 on a 70×70 mm display (≈196 ppi, only ~18% denser).

---

## Findings

### 1. ST7796/ST7796S image-quality registers — and LovyanGFX vs. QDtech init, verbatim

Both sequences were retrieved in full.

**LovyanGFX `Panel_ST7796` list0** (the init you run) — source: https://git.azuze.fr/kawa/PocketTrainer/src/branch/main/.pio/libdeps/lcd147/LovyanGFX/src/lgfx/v1/panel/Panel_ST7796.hpp **[index]** (mirror of github.com/lovyan03/LovyanGFX):

```
F0 C3 / F0 96            (CSCON unlock, command set 2)
B4 01                    1-dot inversion
B6 80 22 3B              display function control
E8 40 8A 00 00 29 19 A5 33   (DOCA)
C1 06                    PWCTR2: VAP = 3.85 + (VCOM + VCOM offset)
C2 A7                    PWCTR3: source drive current low, gamma drive current high
C5 18                    VCOM = 0.9 V (code comment)
E0 F0 09 0B 06 04 15 2F 54 42 3C 17 14 18 1B   positive gamma
E1 E0 09 0B 06 04 03 2B 43 42 3B 16 14 17 1B   negative gamma
F0 3C / F0 69            (lock)  then SLPOUT, DISPON
```
Note what list0 does **not** contain: no C0 (PWCTR1), no B7 (entry mode), no GAMSET (0x26), no C6 (VCOM offset). MADCTL/COLMOD/INVON are handled by LovyanGFX panel code outside list0.

**QDtech/LCDWiki vendor init for MSP3525/MSP3526 specifically** (file header, in Chinese: "3.5 ST7796S IPS initialization") — source: https://www.lcdwiki.com/res/MSP3525_MSP3526/ST7796_Init.txt **[index]**:

```
11 (SLPOUT), delay 120 ms
36 48                    MADCTL: MX + BGR
3A 55                    COLMOD: RGB565
F0 C3 / F0 96            (CSCON unlock)
B4 02                    2-dot inversion
B7 C6                    entry mode
C0 C0 00                 PWCTR1
C1 13                    PWCTR2
C2 A7                    PWCTR3 (same as LovyanGFX)
C5 21                    VCOM
E8 40 8A 1B 1B 23 0A AC 33   (DOCA — bytes 3–6 differ from LovyanGFX)
E0 D2 05 08 06 05 02 2A 44 46 39 15 15 2D 32   positive gamma
E1 96 08 0C 09 09 25 2E 43 42 35 11 11 28 2E   negative gamma
F0 3C / F0 69            (lock), delay 120 ms
21 (INVON) / 29 (DISPON)
```

For contrast, LCDWiki's init for its **4.0″ TN** ST7796 module (MSP4030/4031) is a *third* table — B4=0x00 (column), C5=0x1C, E0 starting `F0 09 13 12 12 2B 3C 44 4B…` — source: https://www.lcdwiki.com/res/MSP4030_MSP4031/ST7796_Init.txt **[index]**. Do not mix these files up; they circulate under the same `ST7796_Init.txt` name. (The TN file also contains an apparent vendor bug: `C2` is written as a register with `A7` then written as a separate register write.)

**What each register actually does (proven, datasheet-level):**

- **E0/E1 (positive/negative gamma correction):** the 14-byte tables map digital code → drive voltage separately for the + and − polarity frames. They set the *shape* of the gray ramp: mid-tone contrast, whether dark grays crush or wash, and gray-ramp smoothness. Zephyr's binding states flatly that E0/E1 have "no default… this setting is panel specific" and are **required** — i.e. Sitronix expects the glass vendor's table, not a generic one. The LovyanGFX and QDtech tables differ in almost every byte (e.g. first byte F0 vs D2, mid-table 54/42/3C vs 44/46/39), so they will produce visibly different mid-tones. Practitioner corroboration that wrong/absent gamma = washed out: Arduino forum users comparing the same panel with and without the explicit gamma table report "decidedly dull and washed-out" without it (that thread is about ILI9341-class panels, so treat as mechanism evidence, not ST7796-specific): https://forum.arduino.cc/t/mcufriend-kbv-library-for-uno-2-4-2-8-3-5-3-6-3-95-inch-mcufriend-shields/353100?page=116 **[index]**. A board integrator porting an LCDWiki ST7796 board reports the first build *without* the vendor power/VCOM/gamma block "looked a little washed out" (4.0″ sibling board, same init family): https://lcdwizard.com/boards/lcdwiki-es3c40p **[index]**. A display-library survey likewise concludes the power/gamma values "depend on the glass, so take them from your panel supplier's init code when you have it", and that TFT_eSPI and LovyanGFX share the same (generic) gamma tables: https://www.displayengineer.com/driver-ic/st7796s **[index]**.
- **C5 (VCOM control):** Zephyr binding: VCOM starts at 0.300 V and rises in 0.025 V steps (max 1.875 V), binding default 0x1C. Arithmetic: LovyanGFX 0x18 → 0.90 V (matches its own comment); QDtech IPS 0x21 → **1.125 V**; QDtech TN file 0x1C → 1.00 V. VCOM is the common-electrode midpoint; if it is offset from the true midpoint, the + frame and − frame produce different luminance for the same gray, which the eye sees as flicker/shimmer, worst on mid-grays and fine patterns. This is the classic factory-calibration parameter: Intersil's app note AN1208 states the VCOM voltage "needs to be placed exactly at the midpoint… to avoid flicker", that the optimum "can differ from panel to panel", and that OEMs "adjust each of the panels coming out of the factory to eliminate flicker" — sources: https://educypedia.org/library/an1208.pdf **[index]** and the ISL45042 calibrator datasheet https://www.datasheets.com/intersil/isl45042irz-t/datasheet.pdf **[index]**. **This is the strongest single explanation for your "subtle shimmer/ripple"**: you are running a VCOM 0.225 V away from the value the module vendor chose for this glass.
- **B4 (inversion mode):** see §2.
- **C1/C2 (power control):** in LovyanGFX's own comments, C1 sets VAP/VAN (GVDD/GVCL = ±(3.85 + VCOM + offset)) — i.e. the *analog swing available to the gamma ladder*; C2 (0xA7 in both inits) sets source/gamma drive current levels. QDtech's C1=0x13 vs LovyanGFX's 0x06 changes the drive-voltage range the gamma tables act over, so gamma and C1 must be transplanted *together* — swapping E0/E1 alone onto a different C1/C5 is a third, untested tuning. QDtech also sets C0=`C0 00`, which LovyanGFX omits entirely.
- **GAMSET (0x26):** selects one of the controller's preset gamma *curves*. **Neither init writes it**, and neither writes F2 gamma-adjust enable. So GAMSET is a red herring in the A/B you are planning: the difference between the two inits is entirely E0/E1 + C0/C1/C5 + B4 + E8. (Folklore check: forum posts that tell you to "try GAMSET" for this controller are importing advice from ILI9341/ST7735-class drivers.)

### 2. Inversion mode and flicker

Proven mechanism (patent literature + driver literature, multiple independent sources): polarity inversion exists to prevent LC degradation; the spatial pattern determines how well ±-frame luminance errors cancel in the eye.

- **Dot inversion** (checkerboard of +/−): "flicker generated between the vertically and horizontally adjacent pixels is offset, [so] higher quality image is produced… in comparison with the other inversion methods", at the cost of the highest driver power. Source: US Patent 8,319,716, https://patents.justia.com/patent/8319716 **[index]**. A second patent source: dot inversion "reduces flicker, horizontal cross-talk, and vertical cross-talk, and results in the highest quality image" of the four schemes, https://patents.justia.com/patent/20040207592 **[index]**.
- **Column inversion:** whole columns share polarity; "crosstalk is often generated between vertical pixels. The crosstalk causes flicker in the form of stripes between vertical lines" (same US8319716 source). A TFT-LCD flicker study summarises: column inversion is lower-power but "vertical line patterns can trigger vertical crosstalk and visible horizontal shimmer", while dot inversion "provides optimal spatial cancellation… and minimises perceptible flicker to the lowest possible level": https://www.slw-ele.com/research-and-optimization-of-flicker-based-on-tft-lcd.html **[index]**.
- **2-dot inversion** (the QDtech value) groups pixels in 2×2-ish blocks: cancellation nearly as good as 1-dot for large-area flicker, lower switching power than 1-dot; it can leave a faint 2-pixel-period pattern on exact checkerboard test images, which a thermostat UI does not contain.

**Answer to the question as posed:** yes — column inversion is a known shimmer/stripe cause, and no vendor here recommends it for this module: the TN sibling uses it (0x00, cheap glass, cost/power-driven), the IPS module's vendor chose 2-dot (0x02), and the generic libraries chose 1-dot (0x01). For a text-heavy UI, 1-dot or 2-dot are both defensible; the A/B that matters is *vendor block vs LovyanGFX block*, not B4 in isolation. One caveat: inversion-mode shimmer only becomes *visible* when VCOM/gamma are also off (the ± frames must actually differ in luminance). B4 alone rarely creates shimmer on a well-tuned panel — which is another reason to transplant the whole vendor block first.

A related, separate shimmer source to rule out on the bench: inversion test pages (e.g. Lagom-style pixel-walk patterns) shimmer on almost any LCD; and VCOM mis-calibration specifically produces "shimmering or vibrating 1×1/2×2 checkerboard grids, faint crawling bands across uniform gray, micro-jitter along edges of fine black text" — a symptom list that matches your complaint closely: https://screen-tester.com/en/knowledge-base/pixel-inversion-and-vcom **[index]** (secondary source; mechanism agrees with AN1208).

### 3. Font rendering in LVGL

- **bpp:** LVGL 9.2 docs: bpp ∈ {1,2,4,8}, "with higher bpp, the edges of the letter can be smoother"; bpp is per-font and memory scales ~linearly (A4 ≈ 4× A1). Your bpp 4 gives **16 alpha levels**. bpp 8 gives 256 and is the cheapest code-only crispness lever available — *but* note the ceiling downstream: those alpha levels are blended into an **RGB565** framebuffer, so edge grays are re-quantised to 32/64 steps per channel anyway. Expect bpp 8 to help most on large display numerals, less on 14–18 px labels. Sources: https://lvgl.io/docs/open/9.2/overview/font **[index]**.
- **Subpixel rendering (the big one you are not using):** same LVGL page: generate with `--lcd` in lv_font_conv (3× memory), set `LV_SUBPX_BGR 1` because your MADCTL is BGR (0x48 in both inits). It "triples the horizontal resolution… resulting in higher quality letter anti-aliasing", and requires the subpixels to be laid out horizontally — true for this panel in its native portrait scan. Caveats: colour fringing on white-on-black is visible to some users at 166 ppi; it only helps horizontally-rendered text (no rotation); test it on a branch before committing. This refutes the premise "LVGL does not do subpixel AA" — stock LVGL bitmap fonts *default* to grayscale AA, but subpixel is a documented, supported mode. lv_font_conv flags: https://github.com/lvgl/lv_font_conv **[index]**.
- **Hinting:** correction to a common assumption — lv_font_conv is itself built on a **WebAssembly build of FreeType** (its README), so your bitmaps are FreeType-rasterised at conversion time; what you lack vs runtime FreeType is not "FreeType vs not", it is (i) control over load/render flags at each size, (ii) any size you didn't pre-render, and (iii) Nunito's own hinting is minimal (typical of Google rounded faces), so at 14–20 px its stems land on fractional pixels and AA has to spread them over 2 px — the classic "soft/fuzzy" look. Why hinting matters at small sizes, in general: hinting snaps stems to the pixel grid; without it "a 0.99-pixel stem… covers parts of two columns… two shades of gray, standing in for one solid stroke": https://sixlabors.com/posts/full-hinting-aligns-truetype-and-cff-glyphs-to-the-pixel-grid/ **[index]** and https://docs.sixlabors.com/articles/fonts/hinting.html **[index]** ("the effect is most visible for small UI text at ordinary screen DPI").
- **Runtime FreeType on ESP32-S3:** officially supported and productised — Espressif's `esp_lvgl_adapter` ships a FreeType example targeting ESP32-S3 (and -P4/-C3): scalable TTF at any size, "professional typography: high-quality anti-aliased text rendering", with stated trade-offs "higher CPU usage for rendering (mitigated by caching)" and "slightly higher memory usage"; the example puts fonts in an 800 KB flash partition, memory-mapped so RAM stays low: https://components.espressif.com/components/espressif/esp_lvgl_adapter/versions/0.7.5/examples/lvgl_freetype_font?language=en **[index]**. LVGL's own FreeType page documents the cache knobs (`LV_FREETYPE_CACHE_SIZE`, FT_FACES/FT_SIZES, SBIT cache for sizes ≤256): https://lvgl.io/docs/open/9.0/libs/freetype.html **[index]**. For a thermostat (a few dozen glyphs, mostly static), the glyph cache warms once and CPU cost is a non-issue after first render. One documented wart: LVGL 9.2 docs say FreeType "does not currently support kerning" (a 9.3-era GitHub issue says the code does call FT_Get_Kerning and had a multi-size bug — check your exact 9.6 behaviour if you rely on kerning): https://github.com/lvgl/lvgl/issues/9367 **[index]**.
- **Spacing/leading:** LVGL exposes `text_letter_space` and `text_line_space` style properties (px, inherited): https://lvgl.io/docs/open/common-widget-features/styles/style-properties **[index]**. No LVGL doc gives magic numbers; typographic practice at 166 ppi is +0–1 px letter-space on small caps/labels and line-space ≈ 20–30% of font size. Treat exact values as bench tuning, not sourced fact. What *is* sourced: at small sizes, **weight beats cleverness** — Apple HIG (quoted in secondary coverage): "Thicker weights are easier to read for smaller font sizes", and W3C's WCAG guidance warns anti-aliasing can make thin fonts "rendered… with a much fainter color than the actual text color defined", recommending stronger strokes or contrast above minimum: https://macmyths.com/slim-fonts-vs-regular-fonts-which-is-more-readable-on-small-screens/ **[index]**. Practical read: Nunito Regular at ≤16 px on black is near the floor; Nunito SemiBold for labels and Bold for numerals will read as "crisper" even with identical rasterisation, because more pixels are fully covered.
- **RGB565 gray roughness (independent of fonts):** LVGL's own dithering tutorial: on 16-bit displays "you've likely encountered ugly color banding… The 65,536 colors available in RGB565 often aren't enough to represent subtle transitions", and dithering (Floyd–Steinberg, at asset-conversion time) makes it "look nearly identical to the original… with zero performance impact at runtime": https://lvgl.io/blog/tutorial-dithering-16bit **[index]**. For *solid* UI grays (cards, dividers — most of an ecobee-style UI) dithering assets doesn't apply; the fix there is choosing grays that are exactly representable and evenly spaced in RGB565, or moving the framebuffer to 18/24-bit (see §6).

### 4. Why an ecobee reads better

What is publicly documented:

| | Your panel | ecobee Premium/Enhanced (2022– ) | ecobee previous gen (STATE5 / ecobee4) |
|---|---|---|---|
| Display | 3.5″, 320×480, 48.96×73.44 mm | 540×540, 70×70 mm display area | 3.5″, 320×480 |
| Density | ≈166 ppi (0.153 mm pitch) | ≈196 ppi | ≈166 ppi — identical to yours |
| Front | module + touch panel, air gap, plastic | "Glass display", metal (zinc) body on Premium | "vivid glass-encased display" |
| Compute | ESP32-S3 + LVGL bitmap fonts, RGB565 | (not published) | 1.5 GHz quad-core Cortex-A35 |

Sources: ecobee's official contractor comparison (display sizes/resolutions, "Glass display", Premium "Metal body, glass display"): https://www.ecobee.com/en-us/contractors/compare-thermostats/ **[index]**; Tom's Guide spec table (Premium display 2.9×2.9″, 540×540): https://www.tomsguide.com/reviews/ecobee-smart-thermostat-premium **[index]**; STATE5 specs (3.5″ 320×480, quad-core 1.5 GHz Cortex-A35, glass-encased): https://www.abt.com/ecobee-Smart-Thermostat-With-Voice-Control-EBSTATE501/p/136133.html **[index]**.

Interpretation, separating fact from inference:

- **Pixel density is a minor factor** (+18% for the current Premium; zero vs the older unit). Anyone who tells you "it's just ppi" is wrong.
- **Factory calibration is the structural difference.** §1: VCOM optimum varies per panel and factories trim it per unit (AN1208). ecobee ships a sealed, single-SKU product whose gamma/VCOM were tuned for its one panel at the factory; you are running a generic library tuning on uncalibrated glass. This is proven as a *mechanism*; that it explains most of *your* delta is inference — but it is testable in one bench session (§Ranked, #1).
- **Colour depth / rendering pipeline (inference, strongly motivated):** a Linux-class SoC (A35 quad-core in the previous gen) renders hinted vector text into a 24-bit framebuffer. Your chain quantises twice: 16 alpha levels (bpp 4), then RGB565. No public source documents ecobee's font family, renderer, panel type (IPS/TN), contrast ratio, brightness in nits, bonding method, or gamma target — **none of that is published; treat any blog claim about "ecobee uses IPS/optical bonding" as folklore.** (One low-quality aggregator page found in search asserted detailed IPS/nits specs for ecobee models that contradict ecobee's own published resolutions; it was disregarded.)
- **Glass front:** documented ("glass display", "clean, seamless glass display front" in ecobee spec sheets: https://cdn11.bigcommerce.com/s-tlmhs0wx2p/content/downloads/EB-STATE6-01%20Spec%20Sheet.pdf **[index]**). A single glass surface over the panel kills the extra reflections of a module+separate-touch+air-gap stack; optical bonding in general removes the air gap (n≈1.0 vs resin n≈1.49), cutting internal reflections and raising *effective* contrast — general mechanism: https://www.hotdisplaytft.com/catalog/custom-ips-display-monitor-supplier-suppliers/ **[index]** (vendor marketing source; mechanism is standard optics, magnitude claims are theirs). Whether ecobee's stack is fully bonded is **not** publicly documented.

### 5. Backlight PWM

- No ST7796/MSP3526-specific PWM guidance exists; the module's LED pin is a raw backlight switch (6 LEDs, 95 mA typ. at full brightness, per the spec above). The controller IC is uninvolved — this is purely your ESP32-S3 LEDC + the module's switching transistor.
- General, sourced guidance: flicker-free dimming means **DC dimming or PWM above ~20 kHz**; low-frequency PWM produces "large light-output swings, especially at low brightness" and the 1–10% brightness region is where cheap drivers misbehave (pulse skipping, jitter): https://www.cdtech-lcd.com/knowledge/how-can-an-lcd-display-achieve-flicker-free-dimming/ **[index]**. ESP32 practice converges on 5 kHz/8-bit LEDC as flicker-free for LED dimming: https://ctrlaltbrian.com/tutorials/esp32-pwm-ledc **[index]**.
- **Countervailing practitioner warning (important for cheap modules):** on a Cheap-Yellow-Display-class board, a field report found the on-board backlight MOSFET has slow turn-off — above ~10 kHz "the MOSFET is effectively always on regardless of duty cycle" and dimming silently stops working; 5 kHz/8-bit worked, 1–2 kHz as fallback: https://github.com/jamesdavid/cyd-scd41-co2-monitor/blob/HEAD/cyd.md **[index]**. Different board, same circuit class as an LVC245A-era QDtech module — so: sweep 1 kHz → 25 kHz on the bench and verify duty actually tracks, rather than assuming higher is better.
- Interaction with the panel: backlight PWM is asynchronous to the ~60 Hz panel refresh; low PWM frequencies (100–500 Hz, a common Arduino default) can beat against refresh and against eye movements (phantom-array effect), which reads as shimmer on high-contrast text edges. If you are currently at a few hundred Hz, moving to ≥5 kHz is a plausible shimmer fix; if you are already ≥5 kHz, PWM is unlikely to be your shimmer source — VCOM (§1) is. Brightness *level* also matters: at the module's full 300 cd/m² in a dim room, users over-constrict and perceive more flicker; an ecobee-style auto-dim to a lower level at night reduces both PWM visibility and gray crush. (Level claim: general; the CDTech source supports the low-brightness end being the sensitive region for driver artefacts.)

### 6. Anything else material

- **MADCTL/BGR and subpixel:** MADCTL 0x48 (both inits) = MX + BGR bit. BGR does not affect grayscale AA at all (grays are channel-symmetric); it matters exactly once — if you enable subpixel fonts, LVGL must be told the order via `LV_SUBPX_BGR 1`, otherwise you get coloured fringes instead of sharpening. LVGL docs, §3 source.
- **Colour depth ceiling:** the ST7796S datasheet describes a 262K-colour (18-bit) controller; LCDWiki claims the ST7796U module supports 16.7M colours in/out. Either way your COLMOD is 0x55 (RGB565). Moving LVGL to `LV_COLOR_DEPTH 24` + COLMOD 0x66 (RGB666, 3 bytes/px over SPI) buys smoother grays/AA blends at +50% flush bandwidth (≈46 ms for a full frame at 80 MHz — irrelevant for a mostly-static thermostat if you flush partial areas). This is a legitimate bench experiment, ranked below dithering/init work because the panel's native ladder is at best 6-bit/channel.
- **TN caveat, in case your unit is a substituted clone:** if a given unit *is* TN, grays are the first casualty off-axis — "a TN panel that looks acceptable dead-center can look completely different once an operator shifts 15 to 20 degrees… that difference shows up first on dark grays", with grayscale inversion as the signature failure: https://www.cdtech-display.com/knowledges/why-should-industrial-screens-choose-ips-over-tn-glass-substrates-for-true-color-consistency/ **[index]**. A thermostat is viewed from standing height, often looking down — exactly the bad TN axis. Diagnostic: tilt test (see below).
- **Pure black background + white text** maximises perceived contrast but also maximises the visibility of (i) VCOM shimmer on the *text's* AA edges, (ii) backlight bleed non-uniformity, and (iii) PWM phantom-array on eye movement. ecobee's UI is not pure black everywhere — its cards are dark grays. Lifting your background to a true #0A0A0A–#111 card structure (as ecobee actually does) hides bleed and makes gray steps a design choice instead of a quantisation accident. (Design observation; not a sourced claim about ecobee internals.)
- **INVON (0x21):** both vendor inits end with INVON and your setup already has it on — for this normally-white IPS glass, inversion ON is the correct, vendor-intended state; toggling it is a negative-image switch, not a quality knob. Don't chase it.
- **SPI at 80 MHz through an LVC245A:** signal-integrity marginality shows up as sparkle/garbled pixels, not as soft text. If you ever see single-pixel noise, drop to 40 MHz as a diagnostic (the LCDWizard board note makes the same recommendation for its sibling board). Not a readability lever for a clean image.

---

## Ranked recommendations

Cost key: **Code** = firmware/config change only · **Bench** = needs an A/B session on the actual unit · **HW** = new hardware.

| # | Lever | Expected effect on readability | Evidence | Cost |
|---|---|---|---|---|
| 1 | **Transplant the whole QDtech MSP3526 vendor init block as one unit** — B4=0x02, B7=0xC6, C0=`C0 00`, C1=0x13, C2=0xA7, C5=0x21, E8=`40 8A 1B 1B 23 0A AC 33`, E0=`D2 05 08 06 05 02 2A 44 46 39 15 15 2D 32`, E1=`96 08 0C 09 09 25 2E 43 42 35 11 11 28 2E`, keep 36=0x48, 3A=0x55, INVON on. Do not cherry-pick E0/E1 alone (C1/C5 define the ladder they act on). | Largest single expected win: correct mid-tone gamma for this glass + VCOM moved 0.90→1.125 V to the vendor's flicker minimum. Targets all three complaints (crispness via mid-tone contrast, gray smoothness, shimmer). | Vendor init file for this exact module; Zephyr (gamma/VCOM are panel-specific); AN1208 (VCOM↔flicker); practitioner "washed out without vendor block" reports. Proven mechanism, effect size on your unit unproven until tried. | Code + Bench (one A/B flash, photograph gray ramp + mid-gray field + small text) |
| 2 | **Subpixel font test: regenerate fonts with `--lcd`, set `LV_SUBPX_BGR 1`** | Triples horizontal text resolution; the closest thing to the "retina" jump available in software at 166 ppi. Risk: colour fringing on white-on-black; 3× font flash. | LVGL 9.2 docs (documented feature, BGR flag). Proven feature; perceived win at 166 ppi is bench-dependent. | Code + Bench |
| 3 | **Raise font bpp 4 → 8** (and keep `--no-compress` for small fonts; compression costs ~30% render time) | Smoother AA edges, finer gray steps in glyph edges; biggest on large numerals. Partially capped by RGB565 destination. | LVGL 9.2 docs (bpp scale, compression cost). Proven. | Code |
| 4 | **Fix the gray palette for RGB565:** pick UI grays that are exactly representable in 5-6-5 and perceptually spaced *after* the new gamma; dither any gradient/image assets (Floyd–Steinberg at build time). | Removes the "grays look rougher" banding/steppiness that no register can fix, because it's quantisation, not tuning. | LVGL dithering tutorial. Proven. | Code |
| 5 | **Typography pass:** Nunito SemiBold for labels ≤18 px, Bold for primary numerals; +1 px letter-space on small all-caps labels; line-space ≈ +20–30% on multi-line text; bump the smallest text +2 px rather than thinning it. | More fully-covered stem pixels = subjectively "crisper" text at identical rasterisation; counters stay open. | Apple HIG/W3C via secondary source (weight at small sizes; AA fades thin strokes). Proven guidance, exact values are tuning. | Code |
| 6 | **Backlight PWM audit:** measure/verify current LEDC frequency; set 5 kHz, 8-bit as the starting point; sweep 1/2/5/10/25 kHz and confirm duty→brightness actually tracks at each (cheap MOSFETs can latch on >~10 kHz); add night dimming rather than running 300 cd/m² in the dark. | Removes PWM/refresh beating and phantom-array shimmer *if* you're currently at low frequency; no effect if already ≥5 kHz. | CDTech (>20 kHz or DC = flicker-free; low-brightness region is the artefact zone); ESP32 LEDC practice (5 kHz); CYD field report (MOSFET ceiling). Mixed proven/practitioner. | Code + Bench |
| 7 | **If shimmer persists after #1: VCOM fine-sweep.** Step C5 ±1–3 counts around 0x21 (0.025 V/step) displaying a 50% gray field + fine text; pick the minimum-flicker value *for that unit*. This is literally what factory calibration does. | Directly minimises residual ±-frame luminance difference — the shimmer term. Per-unit optimum varies, which is why a sealed product beats a module. | AN1208 / ISL45042 (per-panel optimum, factory trim). Proven. | Bench |
| 8 | **Runtime FreeType (LV_USE_FREETYPE) with Nunito TTF from flash, glyph cache sized generously** — or, cheaper, pre-render *more sizes* so no size is ever scaled. | Hinted, size-exact rasterisation at every size; any size without regenerating fonts. On a static thermostat UI the cache makes CPU cost negligible after warm-up. Bigger project change than #2/#3; try those first. | Espressif esp_lvgl_adapter FreeType example (ESP32-S3 supported, trade-offs stated); LVGL FreeType docs. Proven support; benefit over a well-tuned bitmap pipeline at fixed sizes is modest — folklore says "night and day", evidence says "incremental". | Code (medium effort) |
| 9 | **18-bit colour experiment:** `LV_COLOR_DEPTH 24` + COLMOD 0x66 (RGB666) with partial-area flushing. | Smoother grays and AA blends (6-bit/channel ladder end-to-end). +50% SPI bytes per flush; pointless for full-screen animation, fine for a thermostat. | ST7796S datasheet (262K colours) via Zephyr/displayengineer summaries; bandwidth arithmetic is first-principles. Unproven on this glass — bench only. | Code + Bench |
| 10 | **Front-stack upgrade (the ecobee look):** optically bonded cover glass / a module with bonded glass front; or at minimum a single glass lens with full-surface OCA over the touch panel. | Raises effective contrast and kills inter-surface reflections — the "expensive" part of the ecobee read that no register reaches. | ecobee publishes "glass display"; bonding mechanism per display-vendor source. Mechanism proven; ecobee's exact stack unpublished. | HW |
| 11 | **Panel upgrade path, if a respin ever happens:** higher-ppi (≥200) IPS module with vendor init + published contrast ratio, ideally RGB/MIPI interface instead of SPI so 24-bit colour is free. | Removes the density and colour-depth ceilings simultaneously. | Arithmetic from published specs (§4 table). | HW |

**Diagnostic before spending anything (5 minutes, separates the causes):** display (a) a full-screen 50% gray, (b) a 1-px checkerboard, (c) your smallest text. Shimmer on (a)/(b) that changes when you repeat with the vendor init → VCOM/inversion (lever #1/#7). No shimmer but rough gray *ramps* → quantisation (#4/#9). Sharp grays but soft *text* → font pipeline (#2/#3/#5). Image degrades when you tilt the unit / view from below → your unit's glass is TN despite the listing (lever #11, or accept and optimise for the on-axis case).

## Proven vs. folklore — explicit split

**Proven (datasheet/official/multiple sources):** gamma and VCOM are panel-specific and must come from the glass vendor (Zephyr/Sitronix ecosystem); VCOM offset causes ±-frame luminance difference = flicker, and its optimum varies per panel (Intersil AN1208); dot inversion cancels flicker/crosstalk better than column, which produces stripe flicker (patent literature, two sources); RGB565 banding is real and dithering mitigates it (LVGL); LVGL supports bpp 8 and subpixel fonts (LVGL docs); MSP3526 is specified as IPS, 300 cd/m², 166 ppi (QDtech); ecobee Premium is 540×540 on 70×70 mm with a glass display (ecobee).

**Practitioner (single credible report each):** omitting the vendor power/VCOM/gamma block looks "a little washed out" on a sibling LCDWiki ST7796 board; cheap-module backlight MOSFETs can defeat >10 kHz PWM dimming; explicit gamma tables transformed a washed-out hobby panel (different controller family).

**Folklore / not supported — do not act on these:** "B4 0x02 is column inversion" (it's 2-dot); "the MSP3526 is TN" (vendor says IPS — unless your unit is a substituted clone, which only the tilt test can show); "LVGL can't do subpixel AA" (it can); "ecobee's advantage is resolution" (the previous-gen unit is the *same* 320×480; the current one is only ~18% denser); "try GAMSET to fix gamma" (neither init uses it; it's not where these panels are tuned); "INVON on/off is a quality setting" (it's a polarity/negative-image switch, and ON is vendor-intended here); any specific claim about ecobee's panel type, bonding, nits, contrast, or font family (none is published).

## Could not verify

- No practitioner report found that A/B's LovyanGFX list0 vs the QDtech block *on an MSP3526 specifically* with readability (not just "works") as the outcome. The recommendation to transplant is mechanism- + provenance-based, not a reported result. This is the #1 bench experiment to run.
- ecobee: panel technology, contrast ratio, brightness (nits), bonding, gamma target, font family/renderer — not published by ecobee and not reliably reported elsewhere. One search-surfaced aggregator page asserted detailed ecobee display specs (including resolutions contradicting ecobee's own) and was disregarded as unreliable.
- MSP3526 contrast ratio and real (vs. claimed) viewing-angle performance: not in the QDtech spec.
- Whether lv_font_conv's FreeType WASM build applies hinting at conversion, and with what load flags: not documented in its README; the "no hinting" premise in the mission could not be confirmed or refuted from primary sources.
- ST7796S datasheet B4 field encoding was read via Zephyr's binding + LovyanGFX's comment rather than a clean datasheet table extract (the PDF text extraction of the command table is garbled); the 0x00/0x01/0x02 = column/1-dot/2-dot mapping is consistent across both, but is worth a 2-minute check against the printed datasheet (command B4h, DINV field) before hard-coding comments.
- LVGL version in the mission is stated as 9.6; web docs consulted were 9.0/9.2 (font/FreeType behaviour quoted is stable across 9.x, but the FreeType kerning note differs between the 9.2 docs and a 9.3 issue — verify against 9.6 source if it matters).

## Sources

All read 2026-12-08 via web index/full-text fetch:

1. QDtech/LCDWiki MSP3526 vendor init — https://www.lcdwiki.com/res/MSP3525_MSP3526/ST7796_Init.txt
2. LCDWiki MSP4030/4031 TN init (contrast case) — https://www.lcdwiki.com/res/MSP4030_MSP4031/ST7796_Init.txt
3. LCDWiki MSP3525/MSP3526 product page (IPS, ST7796U, 300 cd/m², 0.153 mm) — https://lcdwiki.com/3.5inch_IPS_SPI_Module_ST7796
4. QDtech MSP3525_MSP3526 Specification V1.0 — http://www.lcdwiki.com/res/MSP3525_MSP3526/MSP3525_MSP3526_Specification_EN_V1.0.pdf
5. LovyanGFX Panel_ST7796.hpp list0 (mirror of lovyan03/LovyanGFX) — https://git.azuze.fr/kawa/PocketTrainer/src/branch/main/.pio/libdeps/lcd147/LovyanGFX/src/lgfx/v1/panel/Panel_ST7796.hpp
6. Zephyr ST7796S devicetree binding (VCOM steps, inversion modes, panel-specific gamma) — https://docs.zephyrproject.org/latest/build/dts/api/bindings/display/sitronix%2Cst7796s.html
7. ST7796S library/init survey — https://www.displayengineer.com/driver-ic/st7796s
8. Intersil AN1208, "LCD screens don't flicker — or do they?" (VCOM midpoint, per-panel factory trim) — https://educypedia.org/library/an1208.pdf
9. ISL45042 LCD Module Calibrator datasheet — https://www.datasheets.com/intersil/isl45042irz-t/datasheet.pdf
10. US Patent 8,319,716 (inversion schemes, crosstalk/flicker) — https://patents.justia.com/patent/8319716
11. US Patent App. 20040207592 (dot inversion = highest quality) — https://patents.justia.com/patent/20040207592
12. TFT-LCD flicker/inversion study — https://www.slw-ele.com/research-and-optimization-of-flicker-based-on-tft-lcd.html
13. Pixel inversion / VCOM symptom reference — https://screen-tester.com/en/knowledge-base/pixel-inversion-and-vcom
14. LVGL 9.2 Fonts (bpp, subpixel `--lcd`/`LV_SUBPX_BGR`, kerning, compression cost) — https://lvgl.io/docs/open/9.2/overview/font
15. LVGL FreeType support — https://lvgl.io/docs/open/9.0/libs/freetype.html
16. lv_font_conv (FreeType WASM, `--bpp`/`--lcd` flags) — https://github.com/lvgl/lv_font_conv
17. LVGL dithering on 16-bit displays — https://lvgl.io/blog/tutorial-dithering-16bit
18. LVGL style properties (letter/line space) — https://lvgl.io/docs/open/common-widget-features/styles/style-properties
19. Espressif esp_lvgl_adapter FreeType example (ESP32-S3) — https://components.espressif.com/components/espressif/esp_lvgl_adapter/versions/0.7.5/examples/lvgl_freetype_font?language=en
20. LVGL FreeType kerning issue #9367 — https://github.com/lvgl/lvgl/issues/9367
21. Font hinting explainers — https://sixlabors.com/posts/full-hinting-aligns-truetype-and-cff-glyphs-to-the-pixel-grid/ ; https://docs.sixlabors.com/articles/fonts/hinting.html
22. Font weight at small sizes (Apple HIG / W3C, secondary) — https://macmyths.com/slim-fonts-vs-regular-fonts-which-is-more-readable-on-small-screens/
23. ecobee official thermostat comparison (540×540, 70×70 mm, glass display) — https://www.ecobee.com/en-us/contractors/compare-thermostats/
24. ecobee Premium review/specs (Tom's Guide) — https://www.tomsguide.com/reviews/ecobee-smart-thermostat-premium
25. ecobee SmartThermostat with Voice Control specs (3.5″ 320×480, quad-core A35, glass) — https://www.abt.com/ecobee-Smart-Thermostat-With-Voice-Control-EBSTATE501/p/136133.html
26. ecobee Premium spec sheet (glass front) — https://cdn11.bigcommerce.com/s-tlmhs0wx2p/content/downloads/EB-STATE6-01%20Spec%20Sheet.pdf
27. Flicker-free dimming (DC or >20 kHz PWM; low-brightness artefacts) — https://www.cdtech-lcd.com/knowledge/how-can-an-lcd-display-achieve-flicker-free-dimming/
28. ESP32 LEDC PWM practice (5 kHz LED dimming) — https://ctrlaltbrian.com/tutorials/esp32-pwm-ledc
29. Cheap-module backlight MOSFET PWM ceiling (field report) — https://github.com/jamesdavid/cyd-scd41-co2-monitor/blob/HEAD/cyd.md
30. TN vs IPS gray behaviour — https://www.cdtech-display.com/knowledges/why-should-industrial-screens-choose-ips-over-tn-glass-substrates-for-true-color-consistency/
31. Optical bonding mechanism — https://www.hotdisplaytft.com/catalog/custom-ips-display-monitor-supplier-suppliers/
32. Gamma/washed-out practitioner reports — https://forum.arduino.cc/t/mcufriend-kbv-library-for-uno-2-4-2-8-3-5-3-6-3-95-inch-mcufriend-shields/353100?page=116 ; https://lcdwizard.com/boards/lcdwiki-es3c40p
