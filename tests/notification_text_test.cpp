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
  assert(strcmp(text, "🟢 Електропостачання є.\nМонітор запущено.") == 0); ++checks;
  NotificationText::message(EventType::PowerLost, range, true, text, sizeof(text));
  assert(strcmp(text, "🔴 Електропостачання вимкнено.\nПеред цим живлення було: не менше 2 год 12 хв.\nESP перезапускалася; повна тривалість невідома.") == 0); ++checks;
  NotificationText::message(EventType::PowerRestored, Estimate(Precision::Minimum, 119999), true, text, sizeof(text));
  assert(strcmp(text, "🟢 Електропостачання відновлено.\nТривалість відключення: не менше 1 хв.") == 0); ++checks;
  NotificationText::message(EventType::PowerRestored, Estimate(), false, text, sizeof(text));
  assert(strcmp(text, "🟢 Електропостачання відновлено.\nТривалість відключення невідома.") == 0); ++checks;
  assert(strstr(text, "ESP") == nullptr && strstr(text, "http") == nullptr && strstr(text, "NVS") == nullptr); ++checks;
  NotificationText::estimate(Estimate(Precision::Range, 10000, 50000), text, sizeof(text));
  assert(strcmp(text, "приблизно 30 с") == 0); ++checks;
  assert(HistoryConfig::CHECKPOINT_INTERVAL_MS == 300000); ++checks;
  // Регресія з реального тесту: спостережено 20 с, після скидання можливий
  // діапазон до 2 хв 17 с. Середина не повинна видаватися за виміряну хвилину.
  NotificationText::message(EventType::PowerRestored, Estimate(Precision::Range, 20600, 137000),
                            true, text, sizeof(text), true);
  assert(strstr(text, "не менше 20 с") != nullptr); ++checks;
  assert(strstr(text, "приблизно 1 хв") == nullptr); ++checks;
  assert(strstr(text, "ESP перезапускалася") != nullptr); ++checks;
  NotificationText::message(EventType::PowerRestored, Estimate(Precision::Exact, 20600, 20600),
                            true, text, sizeof(text));
  assert(strstr(text, "приблизно 20 с") != nullptr && strstr(text, "перезапускалася") == nullptr); ++checks;
  NotificationText::message(EventType::PowerRestored, Estimate(Precision::Range, 0, 137000),
                            true, text, sizeof(text));
  assert(strstr(text, "Тривалість відключення невідома") != nullptr); ++checks;
  printf("Notification text: %u checks passed.\n", checks);
  return 0;
}
