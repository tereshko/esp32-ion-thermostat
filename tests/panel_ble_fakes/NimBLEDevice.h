#pragma once

#include <cstdint>
#include <vector>

struct NimBLEScanResults {};

class NimBLEAdvertisedDevice {
 public:
  std::vector<uint8_t> payload;
  const std::vector<uint8_t> &getPayload() const { return payload; }
  int getRSSI() const { return -55; }
};

class NimBLEScanCallbacks {
 public:
  virtual ~NimBLEScanCallbacks() = default;
  virtual void onResult(const NimBLEAdvertisedDevice *) = 0;
  virtual void onScanEnd(const NimBLEScanResults &, int) = 0;
};

class NimBLEScan {
 public:
  int start_calls = 0;
  bool accept_start = true;
  bool active = false;

  void setScanCallbacks(NimBLEScanCallbacks *callbacks, bool) { callbacks_ = callbacks; }
  void setMaxResults(int) {}
  void setActiveScan(bool value) { active = value; }
  void setInterval(int) {}
  void setWindow(int) {}
  bool start(uint32_t, bool, bool) {
    ++start_calls;
    return accept_start;
  }
  void advertise(const NimBLEAdvertisedDevice &device) { callbacks_->onResult(&device); }
  void finish() { callbacks_->onScanEnd({}, 0); }
  void stop() {}

 private:
  NimBLEScanCallbacks *callbacks_ = nullptr;
};

class NimBLEDevice {
 public:
  static bool init(const char *) { return true; }
  static NimBLEScan *getScan() {
    static NimBLEScan scan;
    return &scan;
  }
};
