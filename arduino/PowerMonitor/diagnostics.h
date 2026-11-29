#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <stdarg.h>
#include <inttypes.h>
#include <string.h>

// Журнал читає HTTP-завдання, а записує основний цикл.
// Короткі критичні секції захищають лише копіювання готових структур.
class DiagnosticLog {
 public:
  static constexpr size_t CAPACITY = 96;
  static constexpr size_t LINE_BYTES = 384;

  struct Entry {
    uint64_t sequence = 0;
    uint64_t uptimeMs = 0;
    char text[LINE_BYTES]{};
  };

  void setTime(uint64_t now) {
    portENTER_CRITICAL(&mux_);
    now_ = now;
    portEXIT_CRITICAL(&mux_);
  }

  void printf(const char *format, ...) {
    char buffer[768];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    writeLines(buffer);
  }

  void println(const char *text) { writeLines(text); }

  uint64_t latest() {
    portENTER_CRITICAL(&mux_);
    const uint64_t result = sequence_;
    portEXIT_CRITICAL(&mux_);
    return result;
  }

  bool read(uint64_t sequence, Entry &entry) {
    if (sequence == 0) return false;
    portENTER_CRITICAL(&mux_);
    const Entry &source = entries_[(sequence - 1) % CAPACITY];
    const bool found = source.sequence == sequence;
    if (found) entry = source;
    portEXIT_CRITICAL(&mux_);
    return found;
  }

 private:
  void writeLines(const char *text) {
    while (*text != '\0') {
      const char *end = strchr(text, '\n');
      size_t length = end != nullptr ? static_cast<size_t>(end - text) : strlen(text);
      if (length > 0 && text[length - 1] == '\r') --length;
      if (length > 0) append(text, length);
      if (end == nullptr) break;
      text = end + 1;
    }
  }

  void append(const char *text, size_t length) {
    Entry entry;
    size_t keep = length < LINE_BYTES ? length : LINE_BYTES - 4;
    // Не обрізаємо українську літеру посеред багатобайтового UTF-8 символу.
    if (keep < length) {
      while (keep > 0 && (static_cast<uint8_t>(text[keep]) & 0xc0) == 0x80) --keep;
    }
    memcpy(entry.text, text, keep);
    if (keep < length) {
      memcpy(entry.text + keep, "…", 3);
      keep += 3;
    }
    entry.text[keep] = '\0';
    portENTER_CRITICAL(&mux_);
    entry.sequence = ++sequence_;
    entry.uptimeMs = now_;
    entries_[(entry.sequence - 1) % CAPACITY] = entry;
    portEXIT_CRITICAL(&mux_);
    Serial.printf("[%" PRIu64 " мс] %s\n", entry.uptimeMs, entry.text);
  }

  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  Entry entries_[CAPACITY]{};
  uint64_t sequence_ = 0;
  uint64_t now_ = 0;
};

// Тут немає SSID, пароля Wi-Fi, токена Telegram або ідентифікатора чату.
struct DiagnosticStatus {
  uint32_t sessionId = 0;
  uint32_t bootId = 1;
  uint64_t uptimeMs = 0;
  uint32_t adcMv = 0;
  uint32_t adcRaw = 0;
  uint32_t offThresholdMv = 0;
  uint32_t onThresholdMv = 0;
  uint32_t debounceMs = 0;
  uint32_t pendingEvents = 0;
  uint32_t droppedEvents = 0;
  uint32_t freeHeap = 0;
  uint32_t lastSentEvent = 0;
  uint32_t unconfirmedEvents = 0;
  bool userSubscribed = false;
  uint32_t configuredUsers = 0;
  uint32_t enabledUsers = 0;
  bool outboxAvailable = false;
  bool outboxDirty = false;
  int32_t rssi = 0;
  int32_t lastHttpCode = 0;
  int32_t lastApiCode = 0;
  uint64_t nextAttemptInMs = 0;
  bool wifiConnected = false;
  bool webReady = false;
  bool mdnsReady = false;
  bool backupWifiConfigured = false;
  bool backupWifiStored = false;
  uint8_t wifiNetwork = 0;
  char firmwareVersion[24] = "2026.11.29.3";
  bool timeReady = false;
  bool telegramConfigured = false;
  bool telegramInFlight = false;
  bool pending = false;
  bool powerKnown = false;
  bool historyAvailable = false;
  bool previousValid = false;
  uint32_t previousBoot = 0;
  uint32_t previousAdcMv = 0;
  uint64_t previousUptimeMs = 0;
  uint32_t previousPendingEvents = 0;
  char power[80]{};
  char resetReason[96]{};
  char previousPower[80]{};
  char ip[16]{};
  char telegramStatus[192]{};
  char currentPeriod[320]{};
  char lastPeriod[320]{};
  uint32_t historyIntervalMs = 0;
  uint64_t historyAgeMs = 0;
  bool historyClockReady = false;
  bool historySavedThisBoot = false;
  uint64_t periodStartEarliestUtcMs = 0;
  uint64_t periodStartLatestUtcMs = 0;
  uint64_t lastObservedUtcMs = 0;
  bool storedTimingValid = false;
  uint32_t storedBoot = 0;
  uint64_t storedUptimeMs = 0;
  uint64_t storedStartEarliestUtcMs = 0;
  uint64_t storedStartLatestUtcMs = 0;
  uint64_t storedObservedUtcMs = 0;
  uint64_t storedMinimumMs = 0;
  char storedPower[80]{};
};

class DiagnosticSnapshot {
 public:
  void update(const DiagnosticStatus &status) {
    portENTER_CRITICAL(&mux_);
    status_ = status;
    portEXIT_CRITICAL(&mux_);
  }

  DiagnosticStatus read() {
    portENTER_CRITICAL(&mux_);
    const DiagnosticStatus result = status_;
    portEXIT_CRITICAL(&mux_);
    return result;
  }

 private:
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  DiagnosticStatus status_;
};
