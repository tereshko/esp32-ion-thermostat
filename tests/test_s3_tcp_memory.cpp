#include "framework.h"
#include "esp_heap_caps.h"

// Exercise the S3 allocation path separately from the classic ESP32 TCP tests.
#define CONFIG_SPIRAM_USE_MALLOC 1
constexpr unsigned MALLOC_CAP_SPIRAM = 4;
static bool psram_available;
static unsigned selected_caps;

static void *heap_caps_malloc_prefer(size_t size, size_t count, unsigned first, unsigned second) {
  CHECK_EQ(count, 2);
  CHECK_EQ(first, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  CHECK_EQ(second, MALLOC_CAP_8BIT);
  selected_caps = psram_available ? first : second;
  return heap_caps_malloc(size, selected_caps);
}

#include "../firmware/components/uart_tcp_server/byte_ring.h"

TEST(s3_tcp_prefers_psram_and_falls_back_to_byte_addressable_memory) {
  esphome::uart_tcp_server::ByteRing ring;
  psram_available = true;
  CHECK(ring.allocate(2048));
  CHECK_EQ(selected_caps, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  CHECK_EQ(live_buffers, 1);
  const uint8_t input[] = {1, 2, 3};
  CHECK_EQ(ring.write(input, sizeof(input)), sizeof(input));
  psram_available = false;
  CHECK(ring.allocate(512));
  CHECK_EQ(selected_caps, MALLOC_CAP_8BIT);
  CHECK_EQ(live_buffers, 1);
  CHECK_EQ(ring.available(), 0);
  CHECK_EQ(ring.free_space(), 512);
  ring.release();
  CHECK_EQ(live_buffers, 0);
}

TEST(s3_tcp_exhausted_memory_leaves_ring_empty_and_reusable) {
  esphome::uart_tcp_server::ByteRing ring;
  psram_available = false;
  fail_allocation = true;
  CHECK(!ring.allocate(2048));
  fail_allocation = false;
  CHECK_EQ(ring.capacity(), 0);
  CHECK_EQ(live_buffers, 0);
  CHECK(ring.allocate(2048));
  CHECK_EQ(ring.capacity(), 2048);
}
