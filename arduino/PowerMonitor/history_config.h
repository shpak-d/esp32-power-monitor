#pragma once

#include <stdint.h>

namespace HistoryConfig {
// Компактна контрольна точка 64 байти раз на 5 хвилин. Черга зберігається
// окремо тільки при зміні подій/адресатів/підтверджень, не кожні 5 хвилин.
constexpr uint32_t CHECKPOINT_INTERVAL_MS = 300000;
inline bool checkpointDue(bool dirty, uint64_t now, uint64_t lastSave,
                          uint32_t interval = CHECKPOINT_INTERVAL_MS) {
  return dirty || (interval != 0 && now - lastSave >= interval);
}
// Запас для зіставлення часових шкал різних запусків; це не гарантія точності NTP.
constexpr uint64_t CLOCK_MARGIN_MS = 2000;
}

static_assert(HistoryConfig::CHECKPOINT_INTERVAL_MS == 0 || HistoryConfig::CHECKPOINT_INTERVAL_MS >= 30000,
              "Не записуйте контрольні дані у flash частіше ніж раз на 30 с.");
