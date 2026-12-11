# Panel: as-built hardware, design system, and the display-corruption investigation

The panel firmware itself (build, flush design, init blocks, flags) is
documented in `../panel-fw/README.md`; the original 2026-11-17 design
spec is `PANEL.md` (Russian, ESPHome-era — its §2 pin table is the
*target* map from that spec, not what the bench runs). This file holds
everything else: the hardware as it actually is, the measurements, the
PCB state, the readability research, the UI decisions that are not
already written in the code, and the December 2026 SPI investigation.

## 1. Bench board — the ESP32-S3 clone, and the flash that is

Board №1 (the bench board): a GlobalGo ESP32-S3 dev-board clone,
MAC c4:9e:7e:3b:43:0c, marked **N16R8** (16 MB flash / 8 MB PSRAM).

- **The flash really is 16 MB** (revised 2026-12-10, overturning
  the 2026-12-07 conclusion): `esptool flash-id` reports Boya
  0x68/0x4018, "Detected flash size: 16MB", and reads past 8 MB
  return erased flash, not a wrap-around mirror. The 2026-12-07
  boot loop ("partition 3 … exceeds flash chip size 0x800000") was
  a config bug: only `board_build.flash_size` had been raised,
  but the bootloader header size comes from
  `board_upload.flash_size` (8 MB default for
  esp32-s3-devkitc-1) — the header declared 8 MB, so the 16 MB
  partition table failed verification. Rule: **all three keys
  must agree** (`board_upload.flash_size`,
  `board_build.flash_size`, partition table); verify with
  `esptool image-info` or byte 3 at 0x0 (0x4f = 16 MB). The PSRAM
  is an honest 8 MB octal. `panel-fw` runs the 16 MB layout
  (`default_16MB.csv`); NVS did not move, settings survived.
- Board №2 (same order) is **unverified** — assume nothing about it
  until its flash-id says so.
- A refund for the supposedly mislabelled flash was requested from
  the AliExpress seller (2026-12-07) on the since-overturned
  evidence.
- Sourcing conclusion (2026-12-08, owner): when an honest board is
  bought, buy on provenance, not on spec-sheet numbers — the clone
  does its job; what failed was the label.

## 2. As-built pin map (bench wiring, matches `panel-fw/src/main.cpp`)

Display (MSP3526 module, SPI):

| Signal | GPIO | Notes |
|---|---|---|
| VCC | — | 5 V |
| SCK | 18 | |
| MOSI | 21 | |
| CS | 5 | |
| DC | 10 | |
| RST | 12 | |
| LED (backlight) | 11 | LEDC PWM, see panel-fw README |

Touch (FT6336, I2C `Wire` at 400 kHz):

| Signal | GPIO | Notes |
|---|---|---|
| SDA | 8 | |
| SCL | 9 | |
| INT | 13 | |
| RST | 14 | **Mandatory** — without the hardware reset pulse the controller can stay deaf after an ESP reset (brownout) while the I2C bus looks fine. The firmware pulses it at every boot. |

Peripherals (design reservations; firmware support varies):

| Device | Pins | Notes |
|---|---|---|
| SHT40 (temp/humidity) | Wire1: SDA 15, SCL 16, addr 0x44 | **NO-ACK on the bench** — open question, `../TODO-PANEL-2026-12-06.md` item A1 |
| TSL2591 (lux) | addr 0x29 | Module bought, not soldered |
| LD2410C (presence radar) | TX→GPIO17, RX→GPIO38, OUT→GPIO4, 5 V | |
| I2S (SPH0645 mic + MAX98357A amp) | BCLK 39, WS 40, DIN 41, DOUT 42, SEL→GND | |
| RS-485 (MAX13487E) | TXD 6, RXD 7 | **3.3 V only** — 5 V on the TTL side kills ESP32 GPIO (see `HARDWARE-AND-POWER.md`) |
| Free | GPIO 1, 2, 47, 48 | |

Differences from the `PANEL.md` §2 target map, for the record: the
RS-485 UART is on 6/7 (not 16/17), and the SHT40 sits on its own Wire1
bus at 15/16 (not sharing the touch bus at 8/9).

## 3. The display module (MSP3526) — facts and one corrected advice

- Connector: **1×14 single-row header**. An earlier recommendation to
  use an IDC ribbon cable was wrong — IDC is a dual-row system. The
  correct cheap interconnect is a **glued Dupont female–female
  ribbon** (individual Dupont jumpers glued into a strip), or the
  final PCB.
- The module is **IPS per the vendor** (LCDWiki/QDtech spec): driver
  listed as ST7796U, 320×480, pixel pitch 0.153 mm (≈166 ppi),
  brightness typ. 300 cd/m², 6 white backlight LEDs. **No contrast
  ratio is published anywhere** — any source quoting one is guessing.
- The vendor init block for this exact module is what the firmware
  runs (`PANEL_INIT_VENDOR`, see panel-fw README). LCDWiki's 4.0″ TN
  module (MSP4030/4031) ships a *different* table under the same
  `ST7796_Init.txt` filename — do not mix the two files.

## 4. Parts measurements (manual pass, 2026-12-03)

Measured with calipers before the PCB v2 redraw; these are the numbers
the footprints must match:

| Part | Measurement |
|---|---|
| ESP32-S3 clone board | 62.74 × 25.40 mm; **pin rows 22.86 mm apart** |
| MSP3526 module | 98 × 55.5 mm; mounting holes 92 × 49.5 mm, Ø3.2 |
| SPH0645 mic module | 15.6 × 11.2 mm; pin order **SEL, BCLK, DATA, WS, GND, VDD** |
| MAX98357A module | 18.7 × 17.7 mm; 5 V supply; gain pin NC / ± via 100 kΩ → 9 dB |
| MAX13487E (bus transceiver) | SOIC-8: body 3.90 mm, 5.80 mm over pins, 1.27 mm pitch |
| LD2410C radar | 16 × 22 mm |
| TSL2591 module | 25.5 × 17.8 mm |
| SHT40 module | 25.3 × 18 mm |
| RS-485 module (HSDY) | 53.00 × 21.62 mm |
| Speaker | Ø40 mm, 5 mm thick, 4 Ω 3 W |

## 5. The panel PCB — v1 defects, v2 state

**v1** (ordered 2026-12-02, JLCPCB) is unusable; four defects, all
from trusting listings instead of measuring:

1. The ESP32 footprint's right pin row is shifted: drawn at the
   listing's spacing, the real rows are 22.86 mm apart (§4).
2. The MAX13487E footprint geometry was invented instead of taken from
   the datasheet (real values in §4).
3. The SPH0645 footprint pin order does not match the real module
   order (§4).
4. Connectors J6 and J7 mechanically interfere.

**v2** (redrawn from the §4 measurements): 120 × 90 mm, DRC 0 errors,
electrical verification OK. Power is on-board: J3 → 1 A fuse →
KBP210 bridge → 470 µF → isolated DC-DC (URB4805YMD footprint), with a
10 mm isolation barrier that no track crosses. Mechanical rule: at a
28 mm standoff height, only low collet sockets fit — no tall
headers. **Not ordered.** Ordering waits for the owner's word, plus
two open checks: the RS-485 ground decision (J9 BUS GND) and
verifying the DC-DC pins against the live module. The owner parked
the PCB topic (2026-12-07) — the bench runs on Dupont wiring until he
reopens it.

## 6. Readability research (2026-12-08) — why the ecobee reads better

Full report: `research/READABILITY-RESEARCH-2026-12-08.md`. The
headline findings, and what the project did with them:

Three premises were corrected first:

- The module is **IPS, not TN** (vendor spec) — the viewing-angle
  explanation for the readability gap is mostly wrong.
- LovyanGFX's B4=0x01 is 1-dot inversion; the vendor's B4=0x02 is
  **2-dot**, not column. Neither is the shimmer suspect by itself.
- Subpixel rendering: LVGL's 9.2 documentation describes it
  (`--lcd` fonts + `LV_SUBPX_BGR`), but with the project's pinned
  **LVGL 9.6.0 the subpixel path was tested empirically and produced
  no subpixel rendering** — the project treats subpixel as
  unavailable. (Documentation and bench disagree; the bench wins for
  this build, and the discrepancy is recorded here rather than
  smoothed over.)

The probable cause stack for "less crisp, rougher grays, subtle
shimmer", in order: **(a)** a generic gamma/VCOM tuning (LovyanGFX
list0, VCOM 0.90 V) on glass the vendor tunes at VCOM 1.125 V — VCOM
error is the textbook shimmer cause; **(b)** RGB565 quantisation of
every anti-aliased edge (an ecobee renders into 24-bit); **(c)** font
rasterisation limits (bpp 4 = 16 alpha levels); **(d)** only then
panel/PWM hardware. Pixel density explains almost nothing: the
previous-generation ecobee is the same 320×480 at the same ≈166 ppi,
and the current Premium is only ~18% denser.

Levers applied: the vendor init block as one unit (PR #8, bench
verdict "much better"), bpp 8 fonts with gamma pre-correction
(PR #10), and a palette snapped exactly onto the RGB565 grid
(PR #8). Levers researched but **not** applied: subpixel fonts (see
above), an 18-bit colour path (COLMOD 0x66, +50% flush bandwidth),
runtime FreeType, and a per-unit VCOM fine sweep around 0x21 — all
remain available as bench experiments if the gap ever bothers the
owner again.

## 7. Design system — tokens and where they came from

Full token research: `research/ECOBEE-DESIGN-TOKENS.md`. The one
story worth repeating: the first token pass derived a **blue**
background from the owner's night photos. The blue was an artifact of
the phone's night-mode processing. The owner confirmed in daylight:
**the background is black, `#000000`** (86–94% of pixels in official
renders measure exactly 0,0,0). Every blue-derived token from the
first pass was discarded; structure and composition from the photos
remained valid. Accent blue, re-measured on official renders:
`#1668DC`. Neutral darks: panels `#1F1F1F`, hairlines
`#2A2A2A`–`#363636`. Process rule that came out of this: **colors are
taken from daylight/official sources, never from night photos.**

The ecobee cards' corner silhouette is a squircle (superellipse); the
panel approximates it with LVGL's circular radius — recorded so
nobody "fixes" the corners later without knowing it was a known
approximation.

The frozen font set, the row-layout rules and the standing owner's
rules live in the header comment of `panel-fw/include/theme.h` and
are the authority; §8 below records the decisions that are *not* in
that comment.

## 8. UI decisions not written in the code

- **Mode pill: one fixed size, 74 × 28 px** (owner, 2026-12-07).
  Only the text inside changes (Off/Heat/Cool/Auto). The pill is
  coloured by mode: Cool blue, Heat orange, Off white, Auto a
  half-blue/half-orange outline.
- **The 3 °F heat/cool gap applies only in Auto.** In Heat or Cool
  the setpoints move over their full ranges (heat 50–85, cool
  50–99); entering Auto spreads the pair to 3 °F apart once. Inside
  the Schedule-profile and Vacation editors the pair is still edited
  as a pair and the gap is kept there — the exception is deliberate.
- **Header microphone placement:** the mic icon is centred *by ink*
  (measured glyph bounds) between the weather icon and the hamburger,
  not by slot geometry, and its mute slash is centred with the glyph
  as one composition. (Two builds shipped it visibly off-centre by
  arithmetic centring — see the visual-verification rule in
  `../panel-fw/README.md`.)
- **Bottom bar slot 0 is the temperature circle.** The earlier "home"
  glyph design is unused, closed by design — not a missing feature.
- **Font size history, with reasons:** rows started at 24/22 px;
  PR #16 restacked rows to the two-line ecobee pattern at 22/20;
  PR #17 set names 22 / values 18 — the owner picked variant A from
  side-by-side renders and confirmed the value size on the physical
  panel.
- **Derived Comfort profile (PR #17).** The panel no longer stores a
  manually-edited flag. The displayed profile is *derived*, in this
  order: an active Vacation wins; a non-Auto system mode ⇒ Manual;
  in Auto, the setpoint pair is matched against the profiles in the
  order Home, Away, Sleep, Day, Evening, Night — first match wins,
  no match ⇒ Manual. Selecting a profile in the Comfort screen
  forces system mode Auto. The coupling runs both ways: setting
  Heat/Cool in System Mode shows Comfort = Manual; choosing Home in
  Comfort shows System Mode = Auto.
- **Picking Manual sets Off (2026-12-09).** Manual is a derived
  state with no stored pair, so the comfort picker's Manual row
  needed an explicit action: it sets the system mode to Off, which
  makes the derivation show Manual everywhere without touching the
  pair; the user then picks Heat/Cool himself (still Manual). The
  picker cards also gained title lines the same day — the comfort
  card reads "Comfort Setting" (on a bench photo the titleless
  card had inherited the "System Mode" heading visible behind its
  scrim).
- **One master volume (2026-12-09).** The panel has exactly one
  slider: the master Volume on Settings → Volume, one value for
  every sound the panel makes. It briefly lived on the Voice
  screen (PR #16) and was removed from there the same day it was
  consolidated; a "Doorbell volume" naming was considered and
  cancelled by the owner the same day. Footnote/note paragraphs
  also dropped to a new 16 px note role (font_note) that day, and
  the Brightness auto toggle shortened to "Auto light" (the long
  label clipped into its pill on the physical panel).
- **Wi-Fi provisioning + weather (2026-12-09).** The panel's
  radio is used for the first time: provisioning from the panel
  screen itself (scan, pick, on-panel keyboard; credentials only
  in NVS, namespace `netcfg`) and Open-Meteo weather by ZIP code
  (no API key; geocoding + forecast every 30 min while
  connected). State machine in `panel-fw/src/net.cpp`, polled
  from the main loop; still no Home Assistant link and no OTA.
  Bench verification pending (see `OPEN-ITEMS.md`).
- **Heap budget: LVGL lives in PSRAM (2026-12-10).** The bench
  crash log proved the old LVGL CLIB allocator was consuming
  internal DRAM for the whole UI: screen construction took free
  internal heap from 210,972 bytes to 1,488 bytes, UI-ready free
  heap was 6,504 bytes, and a Wi-Fi scan then panicked with
  `LoadStoreAlignment`, while ~8.27 MB of PSRAM was free. LVGL now
  uses a custom PSRAM-first core allocator
  (`LV_STDLIB_CUSTOM`; `heap_caps_*` with `MALLOC_CAP_SPIRAM`,
  internal RAM only if a PSRAM allocation fails). The two display
  draw buffers are the deliberate exception: setup allocates them
  explicitly with `MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`, outside
  the LVGL allocator. Expected budget after the UI build is on the
  order of 200 KB of free internal heap for Wi-Fi/TLS/DMA work,
  with LVGL objects/styles/labels in PSRAM and fonts in flash.

## 9. The SPI / display-corruption investigation

### 9.1 The 80 MHz question (2026-12-07) — conclusions

Full research: `../RESEARCH-SPI-80MHZ-2026-12-07.md`. In short:

- Through the GPIO matrix, ~40 MHz is the documented territory; the
  native FSPI pins (10/11/12/13 on this chip class) are the real
  80 MHz path. This bench wires the display through the matrix
  (SCK 18 / MOSI 21).
- The ST7796S datasheet write cycle implies ~15 MHz; 80 MHz is a
  ~5.3× overclock of the controller's own numbers. It usually works —
  until wiring, temperature or a particular unit says otherwise.
- Ringing on Dupont leads adds phantom SCK edges: a signal-integrity
  failure looks exactly like random pixel corruption.
- The mitigation ladder, in order: (1) driver-strength / CS-delay
  knobs — **tried first and failed** (Build 1: black screen;
  bisected in Build 1a — both knobs stay off); (2) 33 Ω series
  resistors + short leads; (3) native FSPI pins; (4) the final PCB.

### 9.2 The 2026-12-08/09 incident — artifacts and a black screen

The PR #10 build showed transfer artifacts and one black screen on
the bench. Two diagnostic PRs isolated the variables:

- **PR #13 exonerated −O2.** The optimisation investigation found the
  real trap instead: with `-O2` in both `build_unflags` and
  `build_flags`, the flag handling silently stripped optimisation to
  **−O0**, producing a 1,689,008-byte firmware. The tree now carries
  the diagnostic **−Os**. (Related, harmless: at −O2 the Arduino
  framework's own USBMSC code emits a warning — framework code, not a
  project bug.)
- **PR #14 set the diagnostic 40 MHz** SPI clock. The tree still
  carries it; the bench verdict on 40 MHz vs 80 MHz is still owed by
  the owner.

The external review of 2026-12-08 added the traffic model that ties
the incident together: the scrolling-text (marquee) commit `b4780d0`
(PR #9) made idle redraw traffic **continuous** on six screens —
about 3.7 MB/s on About alone. On marginal Dupont wiring, transfer
slips happen at some low rate all the time; at near-zero idle traffic
they are invisible, and at megabytes per second they are on screen
constantly. The corruption did not start with PR #10 — PR #9 made it
*visible*. The marquee is gone by design (PR #16; the no-scrolling-
text rule in `theme.h` is the standing form of this lesson).

One real race was found in the flush path and is recorded here so it
is not rediscovered as a mystery: when the async flush wait times out
(main.cpp takes the completion semaphore with a 100 ms timeout and
logs `async flush wait timeout — proceeding anyway`), a completion
signal from the *previous* flush can arrive late and be consumed as
the *next* flush's completion — a stale-token race. A second timeout
site logs `flush completion timeout — signalling ready anyway`. The
race is benign at UI traffic levels (the next frame overwrites), but
it is the first suspect if a torn frame ever survives on screen.

**State:** investigation open. The tree carries the diagnostic
configuration (40 MHz, −Os); one traffic source was removed by design
(PR #16); closure waits for the owner's bench verdicts on the
40 MHz build and the `[perf]`/`[hb]` logs
(`OPEN-ITEMS.md`).

### 9.3 HaloWatch reference

`research/HALOWATCH-NOTES.md` records the Apple-Watch-style spring
animation behaviour the owner approved as the motion reference
(picker feel, transitions, list physics, rolling digits). Approved,
not implemented — see `OPEN-ITEMS.md`.

## 10. The `g_scan` ROM-symbol collision (2026-12-10) — naming rule

The deterministic Wi-Fi scan panic (LoadStoreAlignment,
`EXCVADDR 0x3fcea101`, identical across builds and heap states)
was not heap exhaustion, brownout, weather concurrency, or stack
size — all ruled out by bench tests. The scan-results array in
`panel-fw/src/net.cpp` was named `g_scan`, and the ESP32-S3 ROM
linker script pins `g_scan = 0x3fcef854` — the Wi-Fi driver's own
scan state, referenced by `libnet80211.a`. A script assignment
silently wins over a project definition: no linker error, no
warning, `nm` showed `3fcef854 A g_scan`. Our array physically
overlapped driver state; every finished scan wrote SSIDs over it
and the driver wrote back into the array. Whatever touched the
corruption first panicked, which is why the backtraces pointed at
heap locks, `String`, printf and stack checks — symptoms, never
the cause. Renaming to `g_wifi_scan_list` fixed it (31 scans,
0 panics on the bench); full account in
`FIRMWARE-REVIEW-2026-12-10.md`.

**Rule:** a project global must never share a name with a symbol
the ROM linker scripts pin to an address. This is enforced, not
remembered: `panel-fw/tools/check_rom_symbols.py` runs as a
PlatformIO `post:` extra script and fails the build on any clash
between globals defined in `src/` and address symbols in the
framework's `*.ld` files. When a crash's fault address and PC are
bit-identical across builds with different memory layouts, suspect
a deterministic aliasing bug like this before memory pressure.
