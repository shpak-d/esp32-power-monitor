#pragma once

#include <Preferences.h>
#include <stdint.h>
#include "power_timeline.h"

// Стара структура потрібна для перенесення даних із попередньої прошивки.
struct LegacyPowerCheckpoint {
  uint32_t magic = 0x504f5752;
  uint32_t version = 1;
  uint32_t bootId = 0;
  uint32_t state = 0;
  uint64_t uptimeMs = 0;
  uint32_t adcMv = 0;
  uint32_t queuedEvents = 0;
};

struct PowerCheckpoint {
  uint32_t magic = 0x504f5752;
  uint32_t version = 2;
  uint32_t bootId = 0;
  uint32_t state = 0;
  uint64_t uptimeMs = 0;
  uint32_t adcMv = 0;
  uint32_t queuedEvents = 0;
  PowerTiming::SavedTiming timing;
};

static_assert(sizeof(LegacyPowerCheckpoint) == 32 && sizeof(PowerCheckpoint) == 64,
              "Розмір збережених структур має залишатися сумісним між версіями.");

class RestartHistory {
 public:
  void begin() {
    available_ = preferences_.begin("power-history", false);
    if (!available_) return;
    if (preferences_.getBytesLength("checkpoint") == sizeof(PowerCheckpoint)) {
      PowerCheckpoint record;
      const size_t read = preferences_.getBytes("checkpoint", &record, sizeof(record));
      if (read == sizeof(record) && record.magic == 0x504f5752 && record.version == 2 &&
          record.state >= 1 && record.state <= 2) {
        previous_ = record;
        previousValid_ = true;
      }
    } else if (preferences_.getBytesLength("checkpoint") == sizeof(LegacyPowerCheckpoint)) {
      LegacyPowerCheckpoint record;
      if (preferences_.getBytes("checkpoint", &record, sizeof(record)) == sizeof(record) &&
          record.magic == 0x504f5752 && record.version == 1 && record.state >= 1 && record.state <= 2) {
        previous_.bootId = record.bootId;
        previous_.state = record.state;
        previous_.uptimeMs = record.uptimeMs;
        previous_.adcMv = record.adcMv;
        previous_.queuedEvents = record.queuedEvents;
        previousValid_ = true;
      }
    }
    if (previousValid_) {
      current_ = previous_;
      currentValid_ = true;
    }
  }

  bool save(uint32_t state, uint64_t now, uint32_t adcMv, uint32_t queuedEvents,
            const PowerTiming::SavedTiming &timing) {
    if (!available_) available_ = preferences_.begin("power-history", false);
    if (!available_) return false;
    PowerCheckpoint record;
    record.bootId = bootId();
    record.state = state;
    record.uptimeMs = now;
    record.adcMv = adcMv;
    record.queuedEvents = queuedEvents;
    record.timing = timing;
    if (preferences_.putBytes("checkpoint", &record, sizeof(record)) != sizeof(record)) return false;
    current_ = record;
    currentValid_ = true;
    return true;
  }

  bool available() const { return available_; }
  // Журнал подій зберігає стан атомарно з чергою; компактна 5-хвилинна
  // контрольна точка може бути новішою або старішою за нього.
  void restoreLatest(const PowerCheckpoint &record) {
    if (record.magic != 0x504f5752 || record.version != 2 || record.state < 1 || record.state > 2) return;
    if (!previousValid_ || record.bootId > previous_.bootId ||
        (record.bootId == previous_.bootId && record.uptimeMs > previous_.uptimeMs)) {
      previous_ = record;
      previousValid_ = true;
      current_ = record;
      currentValid_ = true;
    }
  }
  void acceptJournalCheckpoint(const PowerCheckpoint &record) {
    current_ = record;
    currentValid_ = true;
  }
  bool previousValid() const { return previousValid_; }
  const PowerCheckpoint &previous() const { return previous_; }
  bool currentValid() const { return currentValid_; }
  const PowerCheckpoint &current() const { return current_; }
  uint32_t bootId() const { return previousValid_ ? previous_.bootId + 1 : 1; }

 private:
  Preferences preferences_;
  PowerCheckpoint previous_;
  PowerCheckpoint current_;
  bool available_ = false;
  bool previousValid_ = false;
  bool currentValid_ = false;
};
