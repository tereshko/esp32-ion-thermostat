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

- ESP32-S3 **N8R8** dev board (8 MB flash, 8 MB octal PSRAM)
- ST7796 320x480 SPI display module (MSP3526 class), portrait, 60 MHz SPI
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

Display output defaults to the **esp_lcd SPI DMA** path with a
**serialized flush**: each strip waits for its own DMA completion
before LVGL may reuse the buffer (the fully asynchronous variant
tore frames on screen changes — two screens composited in bands).
The SPI clock is `PANEL_LCD_SPI_HZ` in `src/main.cpp`, default
**60 MHz** (owner's decision 2026-12-07: 40 MHz ran clean on the
bench's loose Dupont wiring, 80 MHz showed intermittent transfer
corruption there; the final PCB, with the display on short board
traces, may revisit 80 MHz). The LovyanGFX **synchronous**
`pushImage` flush is kept as a fallback — set
`PANEL_FLUSH_ESP_LCD_DMA` to `0` in `src/main.cpp`. The LovyanGFX
*DMA* flush (`pushImageDMA`) stays banned: it panics on this memory
configuration (root cause documented in `src/main.cpp`).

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
