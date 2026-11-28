#pragma once

#include <Preferences.h>
#include <stdint.h>
#include <string.h>

namespace BackupWifi {

struct Record {
  uint32_t magic = 0x57494642;
  uint32_t version = 1;
  uint32_t enabled = 0;
  char ssid[33]{};
  char password[65]{};
  uint8_t reserved[2]{};
};
static_assert(sizeof(Record) == 112, "Keep the saved Wi-Fi record compatible.");

enum class Error : uint8_t { None, Ssid, Password, NewNetworkPassword };
enum class SaveResult : uint8_t { Saved, Unchanged, Invalid, Unavailable, Failed };

inline bool passwordValid(const char *password) {
  const size_t length = strlen(password);
  if (length == 0 || (length >= 8 && length <= 63)) return true;
  if (length != 64) return false;
  for (const char *p = password; *p; ++p)
    if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')))
      return false;
  return true;
}

inline Error prepare(const Record &current, bool enabled, const char *ssid,
                     const char *password, bool keepPassword, Record &next) {
  next = Record();
  if (!enabled) return Error::None;
  if (ssid == nullptr || *ssid == '\0' || strlen(ssid) > 32) return Error::Ssid;
  for (const char *p = ssid; *p; ++p)
    if (static_cast<uint8_t>(*p) < 32 || *p == 127) return Error::Ssid;
  if (keepPassword) {
    if (!current.enabled || strcmp(current.ssid, ssid) != 0) return Error::NewNetworkPassword;
    password = current.password;
  }
  if (password == nullptr || strlen(password) > 64 || !passwordValid(password)) return Error::Password;
  next.enabled = 1;
  memcpy(next.ssid, ssid, strlen(ssid) + 1);
  memcpy(next.password, password, strlen(password) + 1);
  return Error::None;
}

inline bool valid(const Record &record) {
  if (record.magic != 0x57494642 || record.version != 1 || record.enabled > 1 ||
      memchr(record.ssid, '\0', sizeof(record.ssid)) == nullptr ||
      memchr(record.password, '\0', sizeof(record.password)) == nullptr) return false;
  if (!record.enabled) return record.ssid[0] == '\0' && record.password[0] == '\0';
  Record checked;
  return prepare(Record(), true, record.ssid, record.password, false, checked) == Error::None;
}

// Один атомарний NVS blob. Читання й повторне збереження тих самих даних не пишуть flash.
class Storage {
 public:
  void begin(const char *fallbackSsid, const char *fallbackPassword) {
    Record fallback;
    if (fallbackSsid != nullptr && *fallbackSsid &&
        prepare(Record(), true, fallbackSsid, fallbackPassword, false, fallback) == Error::None)
      current_ = fallback;
    available_ = preferences_.begin("backup-wifi", false);
    if (!available_) return;
    Record saved;
    if (preferences_.getBytesLength("settings") == sizeof(saved) &&
        preferences_.getBytes("settings", &saved, sizeof(saved)) == sizeof(saved) && valid(saved)) {
      current_ = saved;
      stored_ = true;
    }
  }

  SaveResult save(const Record &next) {
    if (!valid(next)) return SaveResult::Invalid;
    if (!available_) return SaveResult::Unavailable;
    if (stored_ && memcmp(&current_, &next, sizeof(next)) == 0) return SaveResult::Unchanged;
    if (preferences_.putBytes("settings", &next, sizeof(next)) != sizeof(next)) return SaveResult::Failed;
    current_ = next;
    stored_ = true;
    return SaveResult::Saved;
  }
  const Record &current() const { return current_; }
  bool available() const { return available_; }
  bool stored() const { return stored_; }

 private:
  Preferences preferences_;
  Record current_;
  bool available_ = false;
  bool stored_ = false;
};
}
