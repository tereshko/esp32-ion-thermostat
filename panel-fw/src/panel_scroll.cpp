#include "panel_scroll.h"

#include <Arduino.h>

#include "ui.h"

namespace panel_scroll {
namespace {
esp_lcd_panel_io_handle_t panel = nullptr;
lv_obj_t *settings_list = nullptr;
lv_obj_t *about_list = nullptr;
lv_obj_t *configured_list = nullptr;
Viewport viewport{};
int32_t displayed_offset = 0;
int32_t frame_offset = 0;
bool failed = false;
bool scroll_invalidation = false;
bool content_dirty = false;
bool frame_moved = false;
bool frame_failed = false;

#if PERF_LOG
uint32_t frame_start = 0;
uint32_t frame_bytes = 0;
uint32_t epoch = 0;
uint32_t frames = 0;
uint32_t over_budget = 0;
uint32_t worst_us = 0;
uint32_t bytes_total = 0;
#endif

lv_obj_t *active_list() {
  lv_obj_t *screen = lv_screen_active();
  if (screen == lv_obj_get_screen(settings_list)) return settings_list;
  if (screen == lv_obj_get_screen(about_list)) return about_list;
  return nullptr;
}

esp_err_t set_start(int32_t y) {
  const uint8_t data[] = {static_cast<uint8_t>(y >> 8), static_cast<uint8_t>(y)};
  return esp_lcd_panel_io_tx_param(panel, 0x37, data, sizeof(data));
}

esp_err_t set_viewport(Viewport rows, int32_t panel_height) {
  const int32_t height = rows.height();
  const int32_t bottom_margin = panel_height - rows.bottom;
  const uint8_t data[] = {
    static_cast<uint8_t>(rows.top >> 8), static_cast<uint8_t>(rows.top),
    static_cast<uint8_t>(height >> 8), static_cast<uint8_t>(height),
    static_cast<uint8_t>(bottom_margin >> 8), static_cast<uint8_t>(bottom_margin),
  };
  esp_err_t result = esp_lcd_panel_io_tx_param(panel, 0x33, data, sizeof(data));
  return result == ESP_OK ? set_start(rows.top) : result;
}

void reset_viewport(lv_display_t *display) {
  int32_t height = lv_display_get_vertical_resolution(display);
  if (set_viewport({0, height}, height) != ESP_OK) {
    Serial.println("[scroll] could not reset LCD viewport; restarting");
    ESP.restart();
  }
  configured_list = nullptr;
}

void fallback(lv_display_t *display) {
  reset_viewport(display);
  failed = true;
  lv_obj_invalidate(lv_screen_active());
  Serial.println("[scroll] LCD transfer failed; using regular redraws");
}

void on_scroll(lv_event_t *event) {
  lv_obj_t *list = lv_event_get_target_obj(event);
  if (list == configured_list)
    scroll_invalidation = true;
}

void on_invalidate(lv_event_t *event) {
  if (!configured_list || active_list() != configured_list) return;
  lv_area_t *area = lv_event_get_invalidated_area(event);
  lv_area_t bounds;
  lv_obj_get_coords(configured_list, &bounds);
  if (area->y2 < bounds.y1 || area->y1 > bounds.y2) return;

  // LVGL emits SCROLL immediately before invalidating the whole list.
  const bool scrolling = scroll_invalidation && area->x1 == bounds.x1 &&
      area->x2 == bounds.x2 && area->y1 == bounds.y1 && area->y2 == bounds.y2;
  scroll_invalidation = false;
  const int32_t target = lv_obj_get_scroll_y(configured_list);

  if (!scrolling) {
    content_dirty = true;
    if (target != displayed_offset) {
      // The queued widget update and the scroll may describe different
      // positions. Draw the entire viewport in its final position.
      if (area->y1 > bounds.y1) area->y1 = bounds.y1;
      if (area->y2 < bounds.y2) area->y2 = bounds.y2;
      area->x1 = bounds.x1;
      area->x2 = bounds.x2;
    }
    return;
  }

  if (content_dirty) return;
  const RowSpan exposed = viewport.exposed(displayed_offset, target);
  if (exposed.count == 0) return;
  area->y1 = exposed.first;
  area->y2 = exposed.first + exposed.count - 1;
}

void before_render(lv_display_t *display) {
  lv_obj_t *list = failed ? nullptr : active_list();
  frame_moved = false;
  frame_failed = false;
  if (list != configured_list && configured_list) reset_viewport(display);
  if (!list) return;

  if (!configured_list) {
    lv_area_t bounds;
    lv_obj_get_coords(list, &bounds);
    const int32_t height = lv_display_get_vertical_resolution(display);
    if (lv_display_get_rotation(display) != LV_DISPLAY_ROTATION_0 ||
        bounds.x1 != 0 || bounds.x2 != lv_display_get_horizontal_resolution(display) - 1 ||
        bounds.y1 < 0 || bounds.y2 >= height || bounds.y1 >= bounds.y2)
      return;
    viewport = {bounds.y1, bounds.y2 + 1};
    if (set_viewport(viewport, height) != ESP_OK) {
      // No columns have been painted for this frame yet.
      reset_viewport(display);
      failed = true;
      Serial.println("[scroll] LCD viewport rejected; using regular redraws");
      return;
    }
    configured_list = list;
    displayed_offset = 0;
    // The first paint after entering a screen already invalidates it fully.
    frame_offset = lv_obj_get_scroll_y(list);
  } else {
    frame_offset = lv_obj_get_scroll_y(list);
    frame_moved = frame_offset != displayed_offset;
  }

#if PERF_LOG
  frame_start = micros();
  frame_bytes = 0;
#endif
}

void after_render(lv_display_t *display) {
  scroll_invalidation = false;
  content_dirty = false;
  if (!configured_list) return;
  if (frame_failed ||
      (viewport.wrap(frame_offset) != viewport.wrap(displayed_offset) &&
       set_start(viewport.top + viewport.wrap(frame_offset)) != ESP_OK)) {
    fallback(display);
    return;
  }
  displayed_offset = frame_offset;

#if PERF_LOG
  if (frame_moved) {
    const uint32_t elapsed = micros() - frame_start;
    ++frames;
    if (elapsed > 33000) ++over_budget;
    if (elapsed > worst_us) worst_us = elapsed;
    bytes_total += frame_bytes;
  }
#endif
  frame_moved = false;
}

void on_display(lv_event_t *event) {
  auto *display = static_cast<lv_display_t *>(lv_event_get_target(event));
  switch (lv_event_get_code(event)) {
    case LV_EVENT_INVALIDATE_AREA: on_invalidate(event); break;
    case LV_EVENT_RENDER_START: before_render(display); break;
    case LV_EVENT_REFR_READY: after_render(display); break;
    default: break;
  }
}
}  // namespace

void attach(lv_display_t *display, esp_lcd_panel_io_handle_t io,
            lv_obj_t *settings, lv_obj_t *about) {
  if (!settings || !about) return;
  panel = io;
  settings_list = settings;
  about_list = about;
  lv_obj_add_event_cb(settings, on_scroll, LV_EVENT_SCROLL, nullptr);
  lv_obj_add_event_cb(about, on_scroll, LV_EVENT_SCROLL, nullptr);
  lv_display_add_event_cb(display, on_display, LV_EVENT_INVALIDATE_AREA, nullptr);
  lv_display_add_event_cb(display, on_display, LV_EVENT_RENDER_START, nullptr);
  lv_display_add_event_cb(display, on_display, LV_EVENT_REFR_READY, nullptr);
}

RowSpan map_band(int32_t y, int32_t rows) {
  if (!configured_list) return {y, rows};
  return viewport.map(y, rows, viewport.wrap(frame_offset));
}

void band_written(uint32_t bytes, bool ok) {
  if (!configured_list) return;
  if (!ok) frame_failed = true;
#if PERF_LOG
  if (ok) frame_bytes += bytes;
#else
  (void)bytes;
#endif
}

void report(uint32_t now_ms) {
#if PERF_LOG
  if (now_ms - epoch < 5000) return;
  epoch = now_ms;
  if (frames) {
    Serial.printf("[perf-scroll] %u frames, %u over 33 ms, max %u us, avg %u bytes\n",
                  (unsigned)frames, (unsigned)over_budget, (unsigned)worst_us,
                  (unsigned)(bytes_total / frames));
    frames = over_budget = worst_us = bytes_total = 0;
  }
#else
  (void)now_ms;
#endif
}
}  // namespace panel_scroll
