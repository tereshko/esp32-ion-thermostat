#pragma once
#include <cstdlib>

constexpr unsigned MALLOC_CAP_8BIT = 1, MALLOC_CAP_INTERNAL = 2;
inline bool fail_allocation = false;
inline int live_buffers = 0;
inline void *heap_caps_malloc(size_t size, unsigned) {
  if (fail_allocation) return nullptr;
  void *p = std::malloc(size);
  if (p) ++live_buffers;
  return p;
}
inline void heap_caps_free(void *p) {
  if (p) --live_buffers;
  std::free(p);
}
inline size_t heap_caps_get_free_size(unsigned) { return 0; }
inline size_t heap_caps_get_largest_free_block(unsigned) { return 0; }
