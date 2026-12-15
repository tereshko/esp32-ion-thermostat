#pragma once

#include <stdint.h>

namespace panel_touch {

enum class Contact { Down, Up, Error };
constexpr uint8_t kScrollThreshold = 9;
constexpr uint32_t kSampleMs = 8;

struct Sample {
  uint32_t at;
  uint16_t x, y;
  bool pressed, cancelled;
};

inline bool moved(int32_t origin_x, int32_t origin_y, int32_t x, int32_t y) {
  const int32_t dx = x - origin_x;
  const int32_t dy = y - origin_y;
  return dx >= kScrollThreshold || dx <= -kScrollThreshold ||
         dy >= kScrollThreshold || dy <= -kScrollThreshold;
}


// Lives on the LVGL side so it can see whether a new press interrupted a
// throw. A rejected tap still reaches LVGL as a press and can scroll.
class TapGate {
 public:
  void update(const Sample &sample, bool scroll_in_progress) {
    if (sample.pressed) {
      if (!pressed_) {
        origin_ = sample;
        samples_ = 0;
        blocked_ = scroll_in_progress;
      }
      if (samples_ < kMinimumSamples) ++samples_;
      blocked_ |= moved(origin_.x, origin_.y, sample.x, sample.y);
    } else {
      allowed_ = pressed_ && !sample.cancelled && !blocked_ && samples_ >= kMinimumSamples;
    }
    if (sample.pressed) allowed_ = false;
    pressed_ = sample.pressed;
  }

  bool allowed() const { return allowed_; }

 private:
  static constexpr uint8_t kMinimumSamples = 3;
  Sample origin_{};
  uint8_t samples_ = 0;
  bool pressed_ = false;
  bool blocked_ = false;
  bool allowed_ = true;
};

// Runs at the touch sampling rate, independently of the display refresh.
class Filter {
 public:
  bool update(Contact contact, uint32_t now, uint16_t x, uint16_t y, Sample &out) {
    if (contact == Contact::Down) {
      empty_ = errors_ = 0;
      if (suppress_) return false;
      last_ = {now, x, y, true, false};
    } else if (contact == Contact::Up) {
      errors_ = 0;
      if (empty_ < 2) ++empty_;
      if (empty_ < 2) return false;
      suppress_ = false;
      if (!last_.pressed) return false;
      last_ = {now, last_.x, last_.y, false, false};
    } else {
      empty_ = 0;
      if (errors_ < 6) ++errors_;
      if (errors_ < 6 || !last_.pressed) return false;
      cancel(now, out);
      return true;
    }
    out = last_;
    return true;
  }

  void cancel(uint32_t now, Sample &out) {
    suppress_ = true;
    last_ = {now, last_.x, last_.y, false, true};
    out = last_;
  }

 private:
  Sample last_{};
  uint8_t empty_ = 0;
  uint8_t errors_ = 0;
  bool suppress_ = false;
};

}  // namespace panel_touch
