#pragma once

#include <freertos/FreeRTOS.h>
#include "backup_wifi_settings.h"

// NVS викликається лише HTTP-завданням (або setup до старту завдань).
// Основний цикл отримує тільки коротку захищену копію RAM; flash не пишеться в критичній секції.
class BackupWifiSettings {
 public:
  struct Snapshot {
    BackupWifi::Record record;
    bool available = false;
    bool stored = false;
    uint32_t revision = 0;
  };

  void begin(const char *ssid, const char *password) {
    storage_.begin(ssid, password);
    state_.record = storage_.current();
    state_.available = storage_.available();
    state_.stored = storage_.stored();
  }
  Snapshot read() {
    portENTER_CRITICAL(&mux_);
    const Snapshot copy = state_;
    portEXIT_CRITICAL(&mux_);
    return copy;
  }
  BackupWifi::SaveResult save(const BackupWifi::Record &next) {
    const auto result = storage_.save(next);
    if (result == BackupWifi::SaveResult::Saved) {
      portENTER_CRITICAL(&mux_);
      state_.record = next;
      state_.stored = true;
      ++state_.revision;
      portEXIT_CRITICAL(&mux_);
    }
    return result;
  }

 private:
  BackupWifi::Storage storage_;
  Snapshot state_;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};
