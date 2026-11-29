#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

// Атомарні записи незалежних просторів NVS для тестів перезапуску.
namespace PreferencesStub {
static std::map<std::string, std::vector<uint8_t>> records;
static bool canOpen = true;
static bool canWrite = true;
static unsigned writes = 0;
inline std::vector<uint8_t> &record(const char *space, const char *key) {
  return records[std::string(space) + "/" + key];
}
inline void seed(const char *space, const char *key, const void *data, size_t length) {
  auto &bytes = record(space, key);
  bytes.assign(static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + length);
}
inline void reset() { records.clear(); canOpen = true; canWrite = true; writes = 0; }
}
class Preferences {
 public:
  bool begin(const char *space, bool) { space_ = space; return PreferencesStub::canOpen; }
  size_t getBytesLength(const char *key) { return PreferencesStub::record(space_.c_str(), key).size(); }
  size_t getBytes(const char *key, void *destination, size_t size) {
    const auto &bytes = PreferencesStub::record(space_.c_str(), key);
    if (size != bytes.size()) return 0;
    memcpy(destination, bytes.data(), size);
    return size;
  }
  size_t putBytes(const char *key, const void *source, size_t size) {
    if (!PreferencesStub::canWrite) return 0;
    PreferencesStub::seed(space_.c_str(), key, source, size);
    ++PreferencesStub::writes;
    return size;
  }
 private:
  std::string space_;
};
