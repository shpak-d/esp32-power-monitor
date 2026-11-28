#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../include/notification_text.h"
#include "../include/history_config.h"

using PowerTiming::Estimate;
using PowerTiming::Precision;
using NotificationText::EventType;

int main() {
  unsigned checks = 0;
  char text[512];
  const Estimate range(Precision::Range, 7920000, 8280000);
  assert(NotificationText::representativeMs(range) == 8100000); ++checks;
  assert(NotificationText::representativeMs(Estimate(Precision::Range, UINT64_MAX - 10, UINT64_MAX)) == UINT64_MAX - 5); ++checks;
  NotificationText::estimate(range, text, sizeof(text));
  assert(strcmp(text, "приблизно 2 год 15 хв") == 0); ++checks;
  NotificationText::estimate(Estimate(Precision::Exact, 8131000, 8131000), text, sizeof(text));
  assert(strcmp(text, "приблизно 2 год 16 хв") == 0); ++checks;
  NotificationText::estimate(Estimate(Precision::Exact, 7200000, 7200000), text, sizeof(text));
  assert(strcmp(text, "приблизно 2 год") == 0); ++checks;
  NotificationText::estimate(Estimate(Precision::Exact, 119999, 119999), text, sizeof(text));
  assert(strcmp(text, "приблизно 2 хв") == 0); ++checks;

  // Нижню межу округлюємо вниз, щоб не заявити непідтверджений час.
  NotificationText::estimate(Estimate(Precision::Minimum, 119999), text, sizeof(text));
  assert(strcmp(text, "не менше 1 хв") == 0); ++checks;
  NotificationText::estimate(Estimate(Precision::Minimum, 59999), text, sizeof(text));
  assert(strcmp(text, "не менше 59 с") == 0); ++checks;
  NotificationText::estimate(Estimate(Precision::Minimum, 3659999), text, sizeof(text));
  assert(strcmp(text, "не менше 1 год") == 0); ++checks;
  NotificationText::estimate(Estimate(), text, sizeof(text));
  assert(strcmp(text, "невідомо") == 0); ++checks;
  NotificationText::estimate(Estimate(Precision::Exact, 500, 500), text, sizeof(text));
  assert(strcmp(text, "менше 1 с") == 0); ++checks;

  NotificationText::message(EventType::StartupPresent, range, true, text, sizeof(text));
  assert(strcmp(text, "🟢 Електропостачання увімкнено.") == 0); ++checks;
  NotificationText::message(EventType::PowerLost, range, true, text, sizeof(text));
  assert(strcmp(text, "🔴 Електропостачання вимкнено.\nПеред цим живлення було: приблизно 2 год 15 хв.") == 0); ++checks;
  NotificationText::message(EventType::PowerRestored, Estimate(Precision::Minimum, 119999), true, text, sizeof(text));
  assert(strcmp(text, "🟢 Електропостачання відновлено.\nТривалість відключення: не менше 1 хв.") == 0); ++checks;
  NotificationText::message(EventType::PowerRestored, Estimate(), false, text, sizeof(text));
  assert(strcmp(text, "🟢 Електропостачання відновлено.\nТривалість відключення невідома.") == 0); ++checks;
  assert(strstr(text, "ESP") == nullptr && strstr(text, "http") == nullptr && strstr(text, "NVS") == nullptr); ++checks;
  NotificationText::estimate(Estimate(Precision::Range, 10000, 50000), text, sizeof(text));
  assert(strcmp(text, "приблизно 30 с") == 0); ++checks;
  assert(HistoryConfig::CHECKPOINT_INTERVAL_MS == 0); ++checks;
  printf("Notification text: %u checks passed.\n", checks);
  return 0;
}
