#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <inttypes.h>
#include "power_timeline.h"

namespace NotificationText {

enum class EventType : uint8_t { StartupPresent, PowerLost, PowerRestored, StartupAbsent };

// Середина меж без переповнення uint64_t. Нижня межа не перетворюється на середнє.
inline uint64_t representativeMs(const PowerTiming::Estimate &estimate) {
  if (estimate.precision == PowerTiming::Precision::Range && estimate.maximumMs >= estimate.minimumMs) {
    return estimate.minimumMs + (estimate.maximumMs - estimate.minimumMs) / 2;
  }
  return estimate.minimumMs;
}

inline void duration(uint64_t milliseconds, bool lowerBound, char *text, size_t capacity) {
  if (milliseconds < 60000) {
    const uint64_t seconds = milliseconds / 1000ULL;
    snprintf(text, capacity, "%" PRIu64 " с", seconds);
    return;
  }
  uint64_t minutes = milliseconds / 60000ULL;
  if (!lowerBound && milliseconds % 60000ULL >= 30000ULL) ++minutes;
  const uint64_t hours = minutes / 60ULL;
  const uint64_t remainder = minutes % 60ULL;
  if (hours > 0 && remainder > 0) {
    snprintf(text, capacity, "%" PRIu64 " год %" PRIu64 " хв", hours, remainder);
  } else if (hours > 0) {
    snprintf(text, capacity, "%" PRIu64 " год", hours);
  } else {
    snprintf(text, capacity, "%" PRIu64 " хв", minutes);
  }
}

inline void estimate(const PowerTiming::Estimate &value, char *text, size_t capacity) {
  if (value.precision == PowerTiming::Precision::Unknown) {
    snprintf(text, capacity, "невідомо");
    return;
  }
  const bool lowerBound = value.precision == PowerTiming::Precision::Minimum;
  const uint64_t milliseconds = representativeMs(value);
  if (milliseconds < 1000) {
    snprintf(text, capacity, "%s", lowerBound ? "невідомо" : "менше 1 с");
    return;
  }
  char formatted[96];
  duration(milliseconds, lowerBound, formatted, sizeof(formatted));
  snprintf(text, capacity, "%s%s", lowerBound ? "не менше " : "приблизно ", formatted);
}

inline void message(EventType event, const PowerTiming::Estimate &period, bool havePeriod,
                    char *text, size_t capacity, bool afterRestart = false) {
  if (event == EventType::StartupPresent) {
    snprintf(text, capacity, "🟢 Електропостачання є.\nМонітор запущено.");
    return;
  }
  if (event == EventType::StartupAbsent) {
    snprintf(text, capacity, "🔴 Електропостачання відсутнє.\nМонітор запущено.");
    return;
  }
  // Середина широкого діапазону після скидання не є виміряною тривалістю.
  PowerTiming::Estimate displayed = period;
  if (period.precision == PowerTiming::Precision::Range) {
    displayed = PowerTiming::Estimate(period.minimumMs > 0 ? PowerTiming::Precision::Minimum
                                                          : PowerTiming::Precision::Unknown,
                                      period.minimumMs);
    afterRestart = true;
  }
  const char *note = afterRestart ? "\nESP перезапускалася; повна тривалість невідома." : "";
  const char *heading = event == EventType::PowerLost ? "🔴 Електропостачання вимкнено."
                                                      : "🟢 Електропостачання відновлено.";
  if (!havePeriod || displayed.precision == PowerTiming::Precision::Unknown) {
    snprintf(text, capacity, "%s\n%s%s", heading, event == EventType::PowerLost
                 ? "Тривалість попереднього періоду невідома." : "Тривалість відключення невідома.", note);
    return;
  }
  char formatted[160];
  estimate(displayed, formatted, sizeof(formatted));
  snprintf(text, capacity, "%s\n%s%s.%s", heading,
           event == EventType::PowerLost ? "Перед цим живлення було: " : "Тривалість відключення: ", formatted, note);
}

}  // Короткі повідомлення для Telegram.
