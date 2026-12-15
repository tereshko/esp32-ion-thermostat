#pragma once

#include <esp_lcd_panel_io.h>
#include <lvgl.h>

#include "scroll_geometry.h"

namespace panel_scroll {
void attach(lv_display_t *display, esp_lcd_panel_io_handle_t io,
            lv_obj_t *settings, lv_obj_t *about);
RowSpan map_band(int32_t y, int32_t rows);
void band_written(uint32_t bytes, bool ok);
void report(uint32_t now_ms);
}  // namespace panel_scroll
