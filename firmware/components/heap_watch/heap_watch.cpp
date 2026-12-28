#include "heap_watch.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_private/cache_utils.h"
#include <cstdlib>
#include <new>

// libstdc++ implements the nothrow forms as "call operator new, catch
// bad_alloc". Exceptions are disabled here, so that path aborts instead of
// returning null, and AsyncTCP's own null checks never run: one failed
// allocation for a network event panics the node. These definitions make
// nothrow keep its promise for the whole firmware.
void *operator new(std::size_t size, const std::nothrow_t &) noexcept { return malloc(size > 0 ? size : 1); }
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept { return malloc(size > 0 ? size : 1); }

namespace esphome::heap_watch {

static const char *const TAG = "heap_watch";
static const uint32_t USABLE_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

static RTC_NOINIT_ATTR AllocFailure s_failure;
static portMUX_TYPE s_failure_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_failure_count = 0;

// Runs in the task whose allocation failed, right before a panic if that
// was a plain operator new. It must not allocate, log or wait.
static void IRAM_ATTR on_alloc_failed(size_t size, uint32_t caps, const char *function_name) {
  // Everything below lives in flash.
  if (!spi_flash_cache_enabled())
    return;
  const uint32_t free_bytes = heap_caps_get_free_size(USABLE_CAPS);
  const uint32_t largest_block = heap_caps_get_largest_free_block(USABLE_CAPS);
  const uint32_t now = millis();
  portENTER_CRITICAL_SAFE(&s_failure_lock);
  s_failure.count = s_failure_count + 1;
  s_failure.size = size;
  s_failure.caps = caps;
  s_failure.uptime_ms = now;
  s_failure.free_bytes = free_bytes;
  s_failure.largest_block = largest_block;
  s_failure.set_function(function_name);
  s_failure.seal();
  s_failure_count = s_failure.count;
  portEXIT_CRITICAL_SAFE(&s_failure_lock);
}

void HeapWatch::setup() {
  if (s_failure.valid())
    previous_boot_ = s_failure;
  s_failure.clear();
  heap_caps_register_failed_alloc_callback(on_alloc_failed);

  if (previous_boot_.valid())
    publish_failure_(previous_boot_, "previous boot");
  else if (failed_allocation_sensor_ != nullptr)
    failed_allocation_sensor_->publish_state("none");
}

void HeapWatch::publish_failure_(const AllocFailure &failure, const char *when) {
  char text[200];
  failure.format(text, sizeof(text), when);
  ESP_LOGE(TAG, "Failed allocation, %s", text);
  if (failed_allocation_sensor_ != nullptr)
    failed_allocation_sensor_->publish_state(text);
}

void HeapWatch::update() {
  // Publishing allocates, so a new failure waits for this poll instead of
  // being reported while the heap may still be empty.
  if (s_failure_count != reported_failures_) {
    AllocFailure failure;
    portENTER_CRITICAL_SAFE(&s_failure_lock);
    failure = s_failure;
    portEXIT_CRITICAL_SAFE(&s_failure_lock);
    reported_failures_ = failure.count;
    publish_failure_(failure, "this boot");
  }
  if (free_sensor_ != nullptr)
    free_sensor_->publish_state(heap_caps_get_free_size(USABLE_CAPS));
  if (minimum_sensor_ != nullptr)
    minimum_sensor_->publish_state(heap_caps_get_minimum_free_size(USABLE_CAPS));
  if (largest_block_sensor_ != nullptr)
    largest_block_sensor_->publish_state(heap_caps_get_largest_free_block(USABLE_CAPS));
}

void HeapWatch::snapshot(const char *event) {
  // Without PSRAM the 8-bit figure equals the internal one.
  ESP_LOGI(TAG, "%s: usable heap %u free, %u minimum, %u largest; 8-bit %u free; %u failed allocations", event,
           (unsigned) heap_caps_get_free_size(USABLE_CAPS), (unsigned) heap_caps_get_minimum_free_size(USABLE_CAPS),
           (unsigned) heap_caps_get_largest_free_block(USABLE_CAPS), (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT),
           (unsigned) s_failure_count);
}

void HeapWatch::dump_config() {
  ESP_LOGCONFIG(TAG, "Heap watch:");
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Usable free", free_sensor_);
  LOG_SENSOR("  ", "Usable minimum", minimum_sensor_);
  LOG_SENSOR("  ", "Usable largest block", largest_block_sensor_);
  LOG_TEXT_SENSOR("  ", "Failed allocation", failed_allocation_sensor_);
  snapshot("Now");
}

}  // namespace esphome::heap_watch
