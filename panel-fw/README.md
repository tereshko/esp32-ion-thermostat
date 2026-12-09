# panel-fw — wall panel UI firmware

> **STATUS: EXPERIMENTAL — BENCH TESTING ONLY.**
> This firmware is under active development and is being tested on a
> bench setup. It is not finished, not stable, and not for production
> use. In this build the panel is **not connected to any HVAC
> equipment**: there is no bus link, no network link, and the screens
> run on local state and the panel's own sensors only.

Native (non-ESPHome) firmware for the DIY thermostat wall panel:
a 320x480 portrait touch UI in the style of a modern smart thermostat,
written directly on LovyanGFX + LVGL.

## Hardware

- ESP32-S3 dev board (module marked **N16R8**; the flash chip is
  8 MB — bootloader-verified, see the flash-size note below —
  with 8 MB octal PSRAM)
- ST7796 320x480 SPI display module (MSP3526 class), portrait,
  80 MHz SPI by design (currently set to 40 MHz — diagnostic, see
  the stack note below)
- FT6336 capacitive touch (I2C; raw reader on the default display
  path, LovyanGFX Touch_FT5x06 on the fallback path)
- SHT40 temperature/humidity sensor (I2C 0x44) and TSL2591 light
  sensor (I2C 0x29) on the aux bus (SDA GPIO15, SCL GPIO16)

Pin map and wiring notes: see [`../docs/PANEL.md`](../docs/PANEL.md).

## Stack

- PlatformIO, Arduino framework for ESP32-S3
- ESP-IDF `esp_lcd` (default display output) + LovyanGFX (fallback
  display path, touch driver)
- LVGL 9.6 (UI), CLIB malloc, portrait 320x480
- Nunito fonts (baked with lv_font_conv, `--no-compress`), Material
  Icons glyphs for icons

Display output defaults to the **esp_lcd SPI DMA** path with an
**asynchronous flush** (`PANEL_FLUSH_ASYNC 1` in `src/main.cpp`):
two 20-line draw buffers let LVGL render the next strip while
the previous one is still clocking out; setting the flag to `0`
restores the serialized flush (each strip waits for its own DMA
completion before LVGL may reuse the buffer). The SPI clock is
`PANEL_LCD_SPI_HZ` in `src/main.cpp`: the design value is
**80 MHz** (owner's decision 2026-12-07, shipped since Build 1a),
but the tree currently carries **40 MHz** as a diagnostic step in
the display-corruption investigation (since 2026-12-08); the build
likewise uses -Os instead of the usual -O2 while the investigation
runs. Mind the ESP32-S3
SPI divider ladder when touching it: the direct 80 MHz path is
taken only for requests strictly above 60 MHz, so the earlier
"60 MHz" default silently ran at 40 MHz — the achievable steps
near the top are 80 / 40 / 26.7 MHz. The LovyanGFX
**synchronous** `pushImage` flush is kept as a fallback — set
`PANEL_FLUSH_ESP_LCD_DMA` to `0` in `src/main.cpp`. The LovyanGFX
*DMA* flush (`pushImageDMA`) stays banned: it panics on this memory
configuration (root cause documented in `src/main.cpp`).

Panel tuning (readability pass 2026-12-08): the manual ST7796
init runs the **QDtech vendor block** for this module by default
(`PANEL_INIT_VENDOR 1` in `src/main.cpp`): vendor gamma curves,
C5 VCOM 1.125 V, C1 power and 2-dot inversion, transplanted as
one unit from the LCDWiki MSP3526 init. Set the flag to `0` to
roll back to the LovyanGFX list0 tuning (gamma set B, VCOM
0.90 V) for a bench A/B; the boot banner prints which block is
live. The UI palette in `include/theme.h` is snapped to the
RGB565 grid, and the fonts are bpp 8 — the display numerals from
the start, the twelve text fonts since PR #10, regenerated with
gamma pre-correction (alpha^0.85) in the same pass. Subpixel
rendering is not available: the pinned LVGL 9.6.0 has no working
subpixel font path (verified empirically; see
`docs/PANEL-HARDWARE-AND-DESIGN.md` §6 and `include/lv_conf.h`).

Panel hardware as built, the design system and the SPI corruption
investigation: `docs/PANEL-HARDWARE-AND-DESIGN.md`. Build/PR
history: `docs/HISTORY.md`. Open items: `docs/OPEN-ITEMS.md`.

## Build

1. Install PlatformIO.
2. Copy `include/secrets.h.example` to `include/secrets.h`. The
   current build has no network features and consumes no secrets;
   the file is reserved for the planned network build. `secrets.h`
   is git-ignored — never commit real credentials.
3. Build and flash over USB:

   ```
   pio run
   pio run -t upload
   ```

The partition table is `default_8MB.csv`. Flash size note: the bench
board's chip is 8 MB — bootloader-verified 2026-12-07 (a 16 MB
partition table failed verification against flash chip size
0x800000 and the board boot-looped). The module marking says
N16R8 (16 MB) — trust the bootloader, not the marking.

By design this build has **no Wi-Fi, no OTA and no Home Assistant
link**: flashing is by USB and all state lives on the panel (NVS).

Bench notes: the console runs at **921600 baud with a 2 KB TX
buffer** (the `[perf]`/`[hb]` logs are unreadable at default
settings). The touch reader is a raw FT6336 reader on a 10 ms
indev period with a 3-state read: a press is only trusted after a
clean read, and **more than 5 consecutive read errors force a
release** — a stuck I2C read must never leave a phantom finger on
the screen.

## Host-render harness — the visual-verification gate

`tools/host-render/` renders the panel's screens on the host
(LVGL's PC simulator path) and dumps PNG frames
(`tools/host-render/run.sh`). This is not a convenience: **every
build handed to the bench is verified by eye on these frames
first.** Two shipped builds passed every numeric check and were
visibly wrong on the real panel (the header microphone, centred by
arithmetic twice, off-centre both times) — paper metrics are not
verification. If a change alters any screen, render the frames and
look at them before the build leaves.

## PIN

The lock-screen PIN is stored in NVS under its own Preferences key
and defaults to **`1234`** until changed. Change it on the panel:
**Settings → Change PIN** — enter the current PIN, then the new one
twice. Five wrong attempts in a row lock PIN entry for 60 seconds
(the lock screen shows the countdown). The attempt counter lives in
RAM only: a power cycle resets it. This lock protects against casual
taps and wandering hands, not against PIN guessing by someone with
physical access to the panel.

## Related

- [`../panel-calib-fw/`](../panel-calib-fw/) — ST7796 gamma/inversion
  calibration firmware used to pick the panel register settings by
  eye on the real hardware.
- [`../docs/PANEL.md`](../docs/PANEL.md) — panel hardware notes.
- Root [`../README.md`](../README.md) — the thermostat system this
  panel belongs to.

## License

Code: MIT (see the repository `LICENSE`). Fonts: Nunito is SIL OFL
1.1; Material Icons is Apache 2.0.
