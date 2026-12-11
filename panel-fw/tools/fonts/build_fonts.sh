#!/bin/sh
# Regenerate the TEXT fonts at bpp 8 + alpha-gamma remap (C2+C3,
# external review 2026-12-08, adopted by the owner).
#
# Run from panel-fw/:
#     sh tools/fonts/build_fonts.sh
#
# Each font below is regenerated with lv_font_conv using EXACTLY
# the options recorded in its current src/fonts/*.c header, with
# only --bpp changed 4 -> 8, then passed through
# tools/fonts/font_gamma.py (GAMMA 0.85) exactly once. Re-running
# this script is safe: it always starts from the TTFs.
#
# NOT regenerated here (do not add):
#   font_120, font_huge  - display numerals, already bpp 8, no gamma
#   font_44, font_set    - digit-only display fonts (space, '-',
#                          digits, ':', degree; font_set also '.'
#                          since build 28 for Celsius setpoints),
#                          already bpp 8;
#                          judged display-class like font_120, so
#                          no gamma (C3 applies to text faces)
#   font_msr, font_icon, font_icon24, font_mic_big - icon fonts,
#                          out of C2/C3 scope entirely
# Their lv_font_conv options stay recorded in their .c headers.
set -eu
cd "$(dirname "$0")/../.."   # panel-fw/

CONV=tools/node_modules/.bin/lv_font_conv
RANGE='0x20-0x7E,0xB0,0xB7,0x2013,0x2014,0x2019,0x2212'

gen() {  # ttf size name
  "$CONV" --font "tools/fonts/$1" --size "$2" --bpp 8 --format lvgl \
    --no-compress --no-prefilter --range "$RANGE" -o "src/fonts/$3.c"
  python3 tools/fonts/font_gamma.py "src/fonts/$3.c" 8
}

gen Nunito-400.ttf 15 font_18
gen Nunito-400.ttf 17 font_20
gen Nunito-400.ttf 20 font_24
gen Nunito-700.ttf 27 font_32
gen Nunito-800.ttf 19 font_b24
gen Nunito-800.ttf 26 font_b32
gen Nunito-600.ttf 22 font_body
gen Nunito-400.ttf 18 font_caption
gen Nunito-700.ttf 16 font_m20
gen Nunito-700.ttf 20 font_m24
gen Nunito-700.ttf 28 font_title
gen Nunito-500.ttf 18 font_value
gen Nunito-400.ttf 16 font_note
echo "text fonts regenerated at bpp 8 with gamma 0.85"
