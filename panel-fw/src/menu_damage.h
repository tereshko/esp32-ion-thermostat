#pragma once
#include <stdint.h>
#include <string.h>

namespace menu_damage {
// Bit i means a ten-pixel cell may contain ink. Only skip cells known
// black in BOTH frames. Old ink is always sent, including when erased.
constexpr int width = 320, height = 480, rows = 5;
struct Rect { int x, y, w, h; };

class History {
  uint32_t ink[height];
  uint16_t scratch[rows * width];

 public:
  History() { forget(0, height); }
  void forget(int y, int count) {
    memset(ink + y, 0xff, count * sizeof(*ink));
  }

  // Input is a full-width RGB565 band in LVGL's native byte order.
  // Output rectangles occupy consecutive, disjoint DMA-aligned slices
  // of that same buffer. The caller provides two Rects per five rows.
  int pack(uint16_t *pixels, int y, int count, Rect *out, bool force) {
    int n = 0;
    uint16_t *dst = pixels;
    for (int top = 0; top < count; top += rows) {
      int h = count - top < rows ? count - top : rows;
      uint16_t *src = pixels + top * width;
      uint32_t dirty = 0;
      for (int r = 0; r < h; ++r) {
        uint32_t mask = 0;
        for (int i = 0; i < 32; ++i) {
          uint32_t words[5];
          memcpy(words, src + r * width + i * 10, sizeof(words));
          if (words[0] | words[1] | words[2] | words[3] | words[4])
            mask |= 1u << i;
        }
        uint32_t &old = ink[y + top + r];
        dirty |= old | mask;
        old = mask;
      }
      if (force) continue;
      if (!dirty) continue;
      const int left = __builtin_ctz(dirty), end = 32 - __builtin_clz(dirty);
      // Split at most once, only across a substantial black gap.
      int gap = 0, split = end, run = 0;
      for (int i = left; i < end; ++i) {
        run = (dirty & (1u << i)) ? 0 : run + 1;
        if (run >= 6 && run > gap) {
          gap = run;
          split = i + 1 - run;
        }
      }
      if (!gap && n && out[n-1].x == left * 10 && out[n-1].w == (end-left)*10 &&
          out[n-1].y + out[n-1].h == y + top) {
        out[n-1].h += h;
      } else {
        out[n++] = {left * 10, y + top, (split-left)*10, h};
      }
      if (gap) out[n++] = {(split+gap)*10, y + top, (end-split-gap)*10, h};
      if (!gap && end-left == 32) {
        if (dst != src) memmove(dst, src, h * width * 2);
        dst += h * width;
        continue;
      }
      // Staging protects the right-hand pixels while packing the left.
      memcpy(scratch, src, h * width * 2);
      for (int j = n - (gap ? 2 : 1); j < n; ++j) {
        for (int r = 0; r < h; ++r) {
          memcpy(dst, scratch + r * width + out[j].x, out[j].w * 2);
          dst += out[j].w;
        }
      }
    }
    if (force) { out[0] = {0, y, width, count}; return 1; }
    return n;
  }
};
}  // namespace menu_damage
