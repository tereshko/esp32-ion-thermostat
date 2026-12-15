#pragma once

#include <stdint.h>

namespace panel_scroll {
struct RowSpan {
  int32_t first;
  int32_t count;
};

// Logical rows in [top, bottom) wrap in the controller's GRAM.
// A DMA submission must end before a wrap or a fixed-area boundary.
struct Viewport {
  int32_t top;
  int32_t bottom;

  constexpr int32_t height() const { return bottom - top; }

  constexpr int32_t wrap(int32_t offset) const {
    const int32_t remainder = offset % height();
    return remainder < 0 ? remainder + height() : remainder;
  }

  constexpr RowSpan map(int32_t y, int32_t rows, int32_t offset) const {
    if (y >= bottom || offset == 0) return {y, rows};
    if (y < top) return {y, rows < top - y ? rows : top - y};
    const int32_t ram_y = top + wrap(y - top + offset);
    int32_t contiguous = bottom - y;
    if (bottom - ram_y < contiguous) contiguous = bottom - ram_y;
    return {ram_y, rows < contiguous ? rows : contiguous};
  }

  constexpr RowSpan exposed(int32_t before, int32_t after) const {
    const int32_t delta = after - before;
    if (delta >= height() || delta <= -height()) return {top, height()};
    if (delta > 0) return {bottom - delta, delta};
    return {top, -delta};
  }
};
}  // namespace panel_scroll
