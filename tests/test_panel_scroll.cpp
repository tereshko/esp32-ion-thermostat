#include "framework.h"
#include "../panel-fw/src/scroll_geometry.h"

using panel_scroll::Viewport;
static constexpr Viewport kList{78, 432};

TEST(panel_scroll_only_invalidates_exposed_rows) {
  auto span = kList.exposed(0, 16);
  CHECK_EQ(span.first, 416);
  CHECK_EQ(span.count, 16);
  span = kList.exposed(360, 328);
  CHECK_EQ(span.first, 78);
  CHECK_EQ(span.count, 32);
  CHECK_EQ(kList.exposed(350, 350).count, 0);
  CHECK_EQ(kList.exposed(0, 400).count, 354);
  CHECK_EQ(kList.exposed(400, 0).count, 354);
}

TEST(panel_scroll_splits_dma_at_fixed_zones_and_wrap) {
  auto span = kList.map(75, 20, 16);
  CHECK_EQ(span.first, 75);
  CHECK_EQ(span.count, 3);

  span = kList.map(412, 23, 16);
  CHECK_EQ(span.first, 428);
  CHECK_EQ(span.count, 4);
  span = kList.map(416, 19, 16);
  CHECK_EQ(span.first, 78);
  CHECK_EQ(span.count, 16);
  span = kList.map(432, 3, 16);
  CHECK_EQ(span.first, 432);
  CHECK_EQ(span.count, 3);
}

TEST(panel_scroll_preserves_gram_address_for_content_that_stayed_visible) {
  for (int before : {0, 110, 350, 660}) {
    for (int step : {-33, -1, 1, 16, 60}) {
      const auto exposed = kList.exposed(before, before + step);
      for (int y = kList.top; y < kList.bottom; ++y) {
        if (y >= exposed.first && y < exposed.first + exposed.count) continue;
        CHECK_EQ(kList.map(y + step, 1, kList.wrap(before)).first,
                 kList.map(y, 1, kList.wrap(before + step)).first);
      }
    }
  }
}

TEST(panel_scroll_gram_mapping_is_permutation_inside_viewport) {
  for (int offset : {-400, -1, 0, 1, 16, 353, 354, 355, 900}) {
    bool written[480]{};
    for (int y = 0; y < 480;) {
      const auto span = kList.map(y, 480 - y, kList.wrap(offset));
      CHECK(span.count > 0);
      CHECK(span.first >= 0 && span.first + span.count <= 480);
      for (int i = 0; i < span.count; ++i) {
        const int logical = y + i, physical = span.first + i;
        CHECK(!written[physical]);
        written[physical] = true;
        if (logical < kList.top || logical >= kList.bottom) {
          CHECK_EQ(physical, logical);
        } else {
          CHECK(physical >= kList.top && physical < kList.bottom);
        }
      }
      y += span.count;
    }
  }
}

#include "../panel-fw/src/menu_damage.h"

TEST(panel_menu_damage_preserves_pixels) {
  using namespace menu_damage;
  History history;
  uint16_t display[20 * width], source[20 * width], buffer[20 * width];
  memset(display, 0xfe, sizeof(display));
  unsigned total = 0, sent = 0;
  for (int frame = 0; frame < 160; ++frame) {
    const int offset = frame < 80 ? frame : 160 - frame;
    const int h = 1 + (frame * 7) % 20;
    const int y = 480 - h;
    const bool force = frame % 41 == 0;
    if (frame % 17 == 0) {
      history.forget(y, 1);
      memset(display + (20-h)*width, 0xef, width*2);
    }
    for (int r = 0; r < h; ++r) {
      int line = (y + r + offset) % 58;
      for (int x = 0; x < width; ++x) {
        bool ink = line == 0 || (line > 10 && line < 29 && x >= 16 && x < 133) ||
                   (line > 15 && line < 34 && x >= 279 && x < 294);
        source[r*width+x] = ink && frame % 23 ? (x + 1 + line*width) : 0;
      }
    }
    memcpy(buffer, source, h * width * 2);
    Rect windows[8];
    int n = history.pack(buffer, y, h, windows, force);
    int pos = 0;
    for (int i = 0; i < n; ++i) {
      Rect w = windows[i];
      CHECK(w.x >= 0 && w.x + w.w <= width && w.w > 0 && w.w % 2 == 0);
      CHECK(w.y >= y && w.y + w.h <= height && w.h > 0);
      for (int r = 0; r < w.h; ++r) {
        memcpy(display + (w.y - 460 + r)*width + w.x, buffer + pos, w.w*2);
        pos += w.w;
      }
    }
    CHECK(pos <= width * h);
    if (force) CHECK_EQ(pos, width * h);
    CHECK_EQ(memcmp(display + (20-h)*width, source, h*width*2), 0);
    total += h * width;
    sent += pos;
  }
  CHECK(sent < total * 3 / 4);
}
