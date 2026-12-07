# panel-calib-fw — ST7796 picture calibration firmware

> **STATUS: EXPERIMENTAL — BENCH TESTING ONLY.**
> A one-off bench tool, not a product firmware.

Single-screen calibration utility for the wall panel
([`../panel-fw/`](../panel-fw/)): it draws a fixed test pattern
(16-step grey ramp, neutral grey patches, color strip, text samples
and a replica of the UI picker card) and lets you switch the ST7796
panel register blocks at runtime — vendor block A, LovyanGFX block B,
a captured gamma table C, color inversion on/off, plus GAMSET curve
cycling — so the picture settings can be chosen by eye on the real
glass. The selection persists in NVS across reboots.

Same hardware and stack as panel-fw: ESP32-S3 N8R8, ST7796 320x480
over SPI, FT6336 touch, LovyanGFX + LVGL 9.6, synchronous
`pushImage` flush (DMA flush is prohibited in this project family —
see `src/main.cpp` in panel-fw).

Build exactly like panel-fw (PlatformIO, `default_8MB.csv`, flash
over USB; no Wi-Fi / OTA). Flash size is bootloader-verified 8 MB
on the bench board (2026-12-07; the module marking says 16 MB —
trust the bootloader, not the marking). Usage: see
[`CALIB-INSTRUCTION.md`](CALIB-INSTRUCTION.md).
