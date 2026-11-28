#pragma once

#include <stdint.h>

namespace TelegramDelivery {
// Arduino HTTPClient: -11 — тайм-аут відповіді, -5 — втрата з'єднання після
// передавання запиту. Повтор sendMessage може створити другу копію повідомлення.
inline bool uncertainSend(int httpCode, bool validApiResponse) {
  return httpCode == -11 || httpCode == -5 ||
         (!validApiResponse && (httpCode == 200 || httpCode >= 500));
}
constexpr uint32_t RESPONSE_TIMEOUT_MS = 15000;
constexpr uint32_t COMMAND_POLL_INTERVAL_MS = 15000;
}
