#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Підміна лише для локальних тестів. У прошивці використовується справжня NVS.
namespace PreferencesStub {
static uint8_t data[512]{};
static size_t length = 0;
static bool canOpen = true;
static bool canWrite = true;
static unsigned writes = 0;
inline void reset() {
  memset(data, 0, sizeof(data)); length = 0; canOpen = true; canWrite = true; writes = 0;
}
}

class Preferences {
 public:
  bool begin(const char *, bool) { return PreferencesStub::canOpen; }
  size_t getBytesLength(const char *) { return PreferencesStub::length; }
  size_t getBytes(const char *, void *destination, size_t size) {
    if (size != PreferencesStub::length) return 0;
    memcpy(destination, PreferencesStub::data, size);
    return size;
  }
  size_t putBytes(const char *, const void *source, size_t size) {
    if (!PreferencesStub::canWrite || size > sizeof(PreferencesStub::data)) return 0;
    memcpy(PreferencesStub::data, source, size);
    PreferencesStub::length = size;
    ++PreferencesStub::writes;
    return size;
  }
};
