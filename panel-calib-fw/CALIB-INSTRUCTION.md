# ST7796 picture calibration — how to use

Flash panel-calib-fw the same way as panel-fw (PlatformIO, Upload over USB).
The panel shows a single test screen with four buttons at the bottom.

## What you can switch

- **< Prev / Next >** — five panel register variants:
  - V1: block B + INV ON — the settings used by the main firmware (baseline)
  - V2: block A + INV ON — the module vendor's register block
  - V3: block A + INV OFF
  - V4: block B + INV OFF
  - V5: block C + INV ON — a gamma table captured from a live shield,
    applied on top of block B
- **INV ON/OFF** — toggles color inversion on the current variant.
- **GAMSET** — cycles the panel's built-in gamma curves
  (the current value is shown under the variant name).

The selection is stored in NVS: after a reboot the panel comes back on the
same variant and GAMSET value. Note the variant number (and the GAMSET
value, if you changed it) — those are the settings to bake into the main
firmware.

## What to look at

Judge by the GREYS, not by the color bars:

1. **Grey ramp** (16 steps at the top): every step should be
   distinguishable — no two neighbours merging, no crushed blacks or
   blown-out whites at the ends.
2. **Three grey patches, 25% / 50% / 75%**: the grey must stay NEUTRAL.
   A shift towards blue/cyan or towards pink on these patches is the
   main symptom of a bad gamma table. Look at these, not at the RGB
   strip: color bars look "fine" under almost any gamma.
3. **Picker card at the bottom**: its light-grey selected row is the
   same grey the real menu uses. If it turns blue-ish, that is the
   cyan tint you would see in the actual UI.
4. **Text samples**: check the letters did not go soft or shaky after
   a power/gamma register change (blur or jitter is a bad sign).

The RGBCMY strip is only there to catch gross color errors — do not
judge the variant by it.
