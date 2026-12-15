#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

class Preferences {
 public:
  bool begin(const char *, bool) { return true; }
  void end() {}

  size_t getString(const char *key, char *out, size_t size) {
    return getBytes(key, out, size);
  }
  bool isKey(const char *key) const { return bytes_.count(key) != 0; }
  size_t getBytesLength(const char *key) const {
    const auto entry = bytes_.find(key);
    return entry == bytes_.end() ? 0 : entry->second.size();
  }
  size_t getBytes(const char *key, void *out, size_t size) const {
    const auto entry = bytes_.find(key);
    if (entry == bytes_.end() || entry->second.size() > size) return 0;
    std::memcpy(out, entry->second.data(), entry->second.size());
    return entry->second.size();
  }
  size_t putBytes(const char *key, const void *value, size_t size) {
    const auto *begin = static_cast<const uint8_t *>(value);
    bytes_[key].assign(begin, begin + size);
    return size;
  }

 private:
  inline static std::map<std::string, std::vector<uint8_t>> bytes_;
};
