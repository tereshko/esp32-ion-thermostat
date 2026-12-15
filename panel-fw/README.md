# panel-fw — wall panel UI firmware

> **STATUS: EXPERIMENTAL — BENCH TESTING ONLY.**
> This firmware is under active development and is being tested on a
> bench setup. It is not finished, not stable, and not for production
> use. In this build the panel is **not connected to any HVAC
> equipment**: there is no bus link, and the screens run on local
> state and the panel's own sensors only. (Wi-Fi arrived
> 2026-12-09 — provisioning from the panel screen and weather
> by ZIP; it changes nothing about the HVAC side.)

Native (non-ESPHome) firmware for the DIY thermostat wall panel:
a 320x480 portrait touch UI in the style of a modern smart thermostat,
written directly on LovyanGFX + LVGL.

## Hardware

- ESP32-S3 **N16R8** dev board (16 MB quad flash — verified by
  esptool, see the flash-size note below — with 8 MB octal PSRAM)
- ST7796 320x480 SPI display module (MSP3526 class), portrait,
  SPI using the native FSPI harness (currently 40 MHz
  on the Dupont bench wiring — see the stack note below)
- FT6336 capacitive touch (I2C; raw reader on the default display
  path, LovyanGFX Touch_FT5x06 on the fallback path)
- SHT40 temperature/humidity sensor (I2C 0x44) and TSL2591 light
  sensor (I2C 0x29) on the aux bus (SDA GPIO15, SCL GPIO16)

Pin map and wiring notes: see [`../docs/PANEL.md`](../docs/PANEL.md).

## Stack

- PlatformIO, Arduino framework for ESP32-S3
- ESP-IDF `esp_lcd` (default display output) + LovyanGFX (fallback
  display path, touch driver)
- LVGL 9.6 (UI), custom PSRAM-first allocator, portrait 320x480
- Nunito fonts (baked with lv_font_conv, `--no-compress`), Material
  Icons glyphs for icons

The firmware builds from the checked-in bitmap fonts in [`src/fonts/`](src/fonts/).
The Nunito and Material TTFs in [`tools/fonts/`](tools/fonts/) are retained
for font regeneration only.

Display output defaults to the **esp_lcd SPI DMA** path with the
**asynchronous flush** (PANEL_FLUSH_ASYNC=1 since build 30).
LVGL renders into one 20-line buffer while DMA owns the other.
Set PANEL_FLUSH_ASYNC=0 for the serialized 40-line baseline.
Neither path returns a DMA-owned buffer
to LVGL without completion. A lost completion or ambiguous color
submission logs the failure and restarts the panel; failure to set
the address window before any color submission drops only that strip.
The current panel defaults to native SPI2 at 40 MHz. The display
header on the MSP3526 uses these connections:

| Module pin | ESP32-S3 connection |
| --- | --- |
| 1 VCC | 5 V |
| 2 GND | GND |
| 3 LCD_CS | GPIO10 |
| 4 LCD_RST | GPIO18 |
| 5 LCD_RS / DC | GPIO5 |
| 6 SDI / MOSI | GPIO11 |
| 7 SCK | GPIO12 |
| 8 LED | GPIO21 |
| 9 SDO / MISO | Unconnected |
| 10 CTP_SCL | GPIO9 |
| 11 CTP_RST | GPIO14 |
| 12 CTP_SDA | GPIO8 |
| 13 CTP_INT | GPIO13 |
| 14 SD_CS | Unconnected |

Power off before changing the harness. For the original harness, add
`-DPANEL_LCD_NATIVE_PINS=0` to the build flags. It selects the previous
SPI pin map and 26.7 MHz. `PANEL_LCD_SPI_HZ` can override the clock in
either configuration. The boot log prints the selected pins and clock.

Bench test results with native FSPI: 26.7 and 40 MHz displayed correctly,
including scrolling at 40 MHz. The display stayed black at 80 MHz.
40 MHz is a setting validated on this bench and exceeds the ST7796U's
documented 4-wire SPI timing. The driver counter `winfail` counts
failed window commands. Visual testing is required to detect corruption.

Touch sampling now runs every 8 ms independently of display redraw.
Menu lists allow elastic movement at both ends. A tap on a guarded
row requires three contact samples without swipe movement. A touch
that interrupts inertial scrolling can still drag or stop the list.
A second deliberate tap can activate a row.

## Build

1. Install PlatformIO.
2. Build and flash over USB (no credentials file is needed):

   ```
   pio run
   pio run -t upload
   ```

The partition table is `default_16MB.csv`. Flash size note
(2026-12-10): esptool `flash-id` reports 16 MB (Boya 0x68/0x4018),
and reads past 8 MB return erased flash rather than a mirror of
the start. The 2026-12-07 boot loop ("partition 3 ... exceeds flash
chip size 0x800000") came from raising only `board_build.flash_size`
— the bootloader header takes its size from
`board_upload.flash_size`, which defaulted to 8 MB. Keep all three
keys (`board_upload.flash_size`, `board_build.flash_size`,
`board_build.partitions`) in agreement.

Panel settings and credentials live in NVS. Wi-Fi setup and weather live in
`src/net.cpp`: provisioning from the panel screen itself
(**Settings → Wi-Fi** — scan, pick a network, type the password
on the panel keyboard; credentials are stored only in NVS,
namespace `netcfg`, and are never compiled in) and the
**weather by ZIP code** from Open-Meteo (free, no API key):
enter the ZIP on the Weather screen and the panel shows the
current conditions there and on the main screen, refreshed
every 30 minutes while connected.

Scan requests wait for the active connect or weather operation.
Networks keeps the previous results on a scan error. Wi-Fi setup
uses RAM-only driver storage, waits for disconnect without blocking on
it in the UI loop, and retries the last working pair after an outage.
Only a successful connection can change the stored credential blob.
RSSI is sampled once per second; IP is updated on connection/IP events.
A finished scan refreshes the visible list without waiting for the
one-second UI refresh.

Weather validates the expected JSON sections and rejects malformed or
oversized bodies. Changing ZIP clears the old location's forecast.
The fetch task is separate from the UI; HTTP timeouts are per phase
or inactivity, not an absolute end-to-end deadline.

Settings retain their NVS keys and are saved on the existing idle
schedule, but only changed keys are written. A failed key stays dirty
for retry; changing the filter counter alone no longer writes other
settings. The obsolete `aprof` key is left untouched for rollback.

## Startup and firmware updates

The panel shows startup milestones once the display is ready. After a
different firmware image replaces a previously recorded image, the first
successful boot shows **Finishing update**. USB flash-writing progress
itself is shown by the upload tool on the PC.

To update from a browser, open **Settings → Firmware update** on the
panel. On a PC on the same local network, open the address displayed
on the panel and enter the temporary password. Choose the panel's
application firmware file, firmware.bin. Use the application image
from the panel build or CI artifact. The merged USB image includes
bootloader and partition data and is unsuitable for this upload.

The panel shows bytes accepted for flashing, then verifies the image
and restarts. The upload writes to the other application slot.
The HTTP session accepts new uploads for three minutes while the
update screen is open. It is intended for use on a trusted local network.

## Room BLE sensors

The panel listens for the room sensors itself — no Home Assistant
link, no new build to add one. The sensors are Xiaomi LYWSD03MMC
running the ATC1441 custom firmware (the same sensors the headless
node reads with ESPHome's `atc_mithermometer`).

**Flow:** **Settings → Sensors → Add sensor** opens a 12-second
BLE search. The list uses each sensor's broadcast name and the
last bytes of its MAC to help distinguish identical names.
Sensors that send no name get a label such as ATC_059F8D.
Tap a sensor, type a room name with the on-screen keyboard,
and save. Selecting a saved sensor again lets you rename its
room. Up to eight bindings survive reboots. Existing Nursery and
Bedroom bindings keep their labels. To unassign a sensor, tap
**Remove** on its row in **Sensors**.

The Sensors screen hides unassigned rooms. A paired sensor without
a recent reading shows --. The wall sensor is listed when it has
a reading, and the average is shown when at least two readings
are available. The main screen still shows the wall temperature
(panel SHT40). A paired sensor is refreshed by a passive scan
every 60 seconds. Scans wait for any Wi-Fi scan or connect to finish.

**Format:** service data on UUID 0x181A, 13 bytes: MAC (6),
temperature (signed big-endian tenths of °C), humidity (%),
battery (%), battery voltage (unsigned big-endian mV), and frame
counter. The parser in src/ble_atc.h is covered by host tests;
the scan log reports the number of received advertisements and
accepted ATC1441 packets. PVVX Custom and BTHome use other formats.

**For later:** the future panel steering law reads its input
from `ble_nursery_temp_c()` in `ble_sensors.h` — the picked
nursery sensor's temperature, or "no signal" when nothing is
picked or the reading is stale. The headless node keeps its own
BLE path untouched; if the panel ever needs a sensor that lives
only in Home Assistant, the companion piece is an HA template
sensor (`sensor.nursery_temperature`) repointed in the HA UI,
which the panel would read over an HA API client that does not
exist yet — that client is the missing piece, not the picker.

## Menu redraws

Build 30 uses normal LCD coordinates. On General, Settings and About,
full-width partial redraws skip cells that were black and remain black.
The mask tracks ten pixels per bit per row. A five-row block uses at
most two windows. A narrow widget update or a failed address setup
invalidates history for the affected rows. Full screen refreshes still
send every pixel, including the periodic idle repaint. Compare
[perf-menu] bytes with [perf] frames and handler times during a drag.
Savings depend on the content and the size of each movement.

Build 29's experimental ST7796U vertical scrolling is disabled after
visible artifacts and continued stuttering. To reproduce that experiment
only, set PANEL_FLUSH_ASYNC=0 and PANEL_HARDWARE_SCROLL=1.
Check slow and fast drags, reversals, list endpoints, toggles after
scrolling, and screen transitions on the physical panel.

## Validation

Run the host tests with `sh tests/run.sh` from the repository root.
To also test the weather parser, set `CJSON_SOURCE_DIR` to a host copy
of cJSON v1.7.19 (the SDK version), containing `cJSON.c` and `cJSON.h`.

On the panel, use `[perf]` for redraw/handler timing and `[hb]` for
free bytes and largest free block by memory capability (internal, DMA,
PSRAM). Repeated scans, failed connections, and screen navigation should
not cause a persistent decline after the panel has warmed up. Compare
the same scripted navigation on each build; PNG rendering checks layout,
not latency or DMA timing.

## PIN

In **Settings → PIN**, switching on **PIN lock** asks for a new
four-digit PIN and confirmation. Switching it off clears the active
PIN, so enabling it again requires setup. **Change PIN** checks the
current PIN before asking for the new PIN twice.

Five wrong attempts in a row lock PIN entry for 60 seconds
(the lock screen shows the countdown). The attempt counter lives in
RAM only: a power cycle resets it. This lock protects against casual
taps and wandering hands, not against PIN guessing by someone with
physical access to the panel.

## Factory reset

Open **Settings → Factory reset** and confirm **Erase settings** to
clear the panel's PIN, Wi-Fi credentials, sensor assignments, weather
ZIP code and time zone, and restore factory defaults for thermostat
modes, setpoints, schedules, and other panel settings. The panel then
restarts into its current firmware. Settings on the separate thermostat
controller are outside this reset.

## Related

- [`../docs/PANEL.md`](../docs/PANEL.md) — panel hardware notes.
- Root [`../README.md`](../README.md) — the thermostat system this
  panel belongs to.

## License

Code: MIT (see the repository `LICENSE`). Fonts: Nunito is SIL OFL
1.1; Material Icons is Apache 2.0.
