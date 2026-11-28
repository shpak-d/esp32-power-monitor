#pragma once

#include <stdint.h>

namespace HistoryConfig {
// Час накопичується в RAM. 0 вимикає періодичні записи: NVS оновлюється
// при підтвердженні стану/переходу та після першої синхронізації NTP.
// За потреби точніших меж після повного скидання можна задати, наприклад, 3600000.
constexpr uint32_t CHECKPOINT_INTERVAL_MS = 0;
inline bool checkpointDue(bool dirty, uint64_t now, uint64_t lastSave,
                          uint32_t interval = CHECKPOINT_INTERVAL_MS) {
  return dirty || (interval != 0 && now - lastSave >= interval);
}
// Запас для зіставлення часових шкал різних запусків; це не гарантія точності NTP.
constexpr uint64_t CLOCK_MARGIN_MS = 2000;
}

static_assert(HistoryConfig::CHECKPOINT_INTERVAL_MS == 0 || HistoryConfig::CHECKPOINT_INTERVAL_MS >= 30000,
              "Не записуйте контрольні дані у flash частіше ніж раз на 30 с.");
