#pragma once

#include <Preferences.h>
#include <stdint.h>

// Другий користувач підписується явною командою /start. Його ID не публікується.
class TelegramSubscription {
 public:
  void begin(int64_t userId) {
    userId_ = userId;
    available_ = preferences_.begin("telegram-user", false);
    Record record;
    if (available_ && userId > 0 && preferences_.getBytesLength("subscriber") == sizeof(record) &&
        preferences_.getBytes("subscriber", &record, sizeof(record)) == sizeof(record) &&
        record.magic == 0x53554254 && record.version == 1 && record.userId == userId && record.active <= 1) {
      active_ = record.active != 0;
      stored_ = true;
      storedActive_ = active_;
    }
  }
  bool active() const { return active_; }
  bool setActive(bool active) {
    if (userId_ <= 0) return false;
    active_ = active;
    if (stored_ && storedActive_ == active) return true;
    if (!available_) return false;
    Record record;
    record.userId = userId_;
    record.active = active ? 1 : 0;
    if (preferences_.putBytes("subscriber", &record, sizeof(record)) != sizeof(record)) return false;
    stored_ = true;
    storedActive_ = active;
    return true;
  }
 private:
  struct Record {
    uint32_t magic = 0x53554254;
    uint32_t version = 1;
    int64_t userId = 0;
    uint32_t active = 0;
    uint32_t reserved = 0;
  };
  Preferences preferences_;
  int64_t userId_ = 0;
  bool available_ = false;
  bool active_ = false;
  bool stored_ = false;
  bool storedActive_ = false;
};
