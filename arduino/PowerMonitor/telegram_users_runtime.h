#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "telegram_users.h"

class TelegramUserSettings {
 public:
  struct Snapshot {
    TelegramUsers::Record record;
    uint32_t revision = 0;
    bool available = false;
  };
  void begin(int64_t adminId) {
    adminId_ = adminId;
    mutex_ = xSemaphoreCreateMutex();
    storage_.begin(adminId);
    state_.record = storage_.read();
    state_.available = mutex_ != nullptr && storage_.available();
  }
  int64_t adminId() const { return adminId_; }
  Snapshot read() {
    portENTER_CRITICAL(&mux_);
    const Snapshot copy = state_;
    portEXIT_CRITICAL(&mux_);
    return copy;
  }
  TelegramUsers::Result update(TelegramUsers::Operation operation, int64_t id, bool enabled = true) {
    if (mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(5000)) != pdTRUE)
      return TelegramUsers::Result::Unavailable;
    const auto result = storage_.update(operation, id, enabled);
    if (result == TelegramUsers::Result::Saved) {
      portENTER_CRITICAL(&mux_);
      state_.record = storage_.read();
      ++state_.revision;
      portEXIT_CRITICAL(&mux_);
    }
    xSemaphoreGive(mutex_);
    return result;
  }
 private:
  TelegramUsers::Storage storage_;
  int64_t adminId_ = 0;
  Snapshot state_;
  SemaphoreHandle_t mutex_ = nullptr;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};
