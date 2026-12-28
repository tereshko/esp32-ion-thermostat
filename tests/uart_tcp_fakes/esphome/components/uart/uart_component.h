#pragma once
#include <cstddef>
#include <cstdint>
namespace esphome::uart {
enum class UARTFlushResult { UART_FLUSH_RESULT_ASSUMED_SUCCESS };
struct UARTComponent {
  virtual ~UARTComponent() = default;
  virtual void write_array(const uint8_t *, size_t) = 0;
  virtual bool peek_byte(uint8_t *) = 0;
  virtual bool read_array(uint8_t *, size_t) = 0;
  virtual size_t available() = 0;
  virtual size_t available_for_write() = 0;
  virtual UARTFlushResult flush() = 0;
  virtual void load_settings(bool) = 0;
  virtual void check_logger_conflict() = 0;
};
}
