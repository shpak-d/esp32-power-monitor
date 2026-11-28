#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <esp_sntp.h>
#include <time.h>
#include <sys/time.h>
#include <inttypes.h>
#include <string.h>
#include "diagnostics.h"
#include "backup_wifi_runtime.h"
#include "diagnostics_web.h"
#include "restart_history.h"
#include "history_config.h"
#include "notification_text.h"
#include "telegram_access.h"
#include "telegram_subscription.h"
#include "telegram_delivery.h"
#include "time_config.h"
#include "wifi_failover.h"

#if __has_include("config.access.h")
#include "config.access.h"
#else
#include "config.access.h.example"
#endif

#if __has_include("config.h")
#include "config.h"
#else
#include "config.h.example"
#pragma message("Створіть include/config.h для налаштування Wi-Fi та Telegram.")
#endif

static_assert(Config::ADC_PIN == 4, "Цей проєкт використовує GPIO4 / ADC1_CH4.");
static_assert(Config::ADC_SAMPLES > 0, "Потрібен хоча б один відлік ADC.");
static_assert(Config::POWER_OFF_THRESHOLD_MV < Config::POWER_ON_THRESHOLD_MV,
              "Поріг вимкнення має бути нижчим за поріг увімкнення.");
static_assert(Config::POWER_ON_THRESHOLD_MV <= 2500, "Перевірте діапазон ADC ESP32-C3.");
static_assert(Config::EVENT_QUEUE_CAPACITY >= 2, "Черга має вміщувати щонайменше дві події.");
static_assert(Config::ADC_SAMPLE_INTERVAL_MS > 0 && Config::POWER_DEBOUNCE_MS > 0,
              "Інтервали вимірювання й підтвердження мають бути додатними.");
static_assert(Config::TELEGRAM_RETRY_MIN_MS > 0 &&
                  Config::TELEGRAM_RETRY_MIN_MS <= Config::TELEGRAM_RETRY_MAX_MS,
              "Перевірте інтервали повторних спроб.");
static_assert(Config::HTTP_CONNECT_TIMEOUT_MS > 0 && Config::HTTP_READ_TIMEOUT_MS > 0,
              "Мережеві тайм-аути мають бути додатними.");

namespace {

DiagnosticLog Log;
DiagnosticSnapshot diagnosticSnapshot;
BackupWifiSettings backupWifiSettings;
DiagnosticWeb diagnosticWeb(Log, diagnosticSnapshot, backupWifiSettings);
RestartHistory restartHistory;
TelegramSubscription userSubscription;
portMUX_TYPE subscriptionMux = portMUX_INITIALIZER_UNLOCKED;
bool userSubscribed = false;

bool userIsSubscribed() {
  portENTER_CRITICAL(&subscriptionMux);
  const bool active = userSubscribed;
  portEXIT_CRITICAL(&subscriptionMux);
  return active;
}

// Викликається тільки мережевим завданням; читання в loop бере лише прапорець RAM.
void setUserSubscribed(bool active) {
  const bool saved = userSubscription.setActive(active);
  portENTER_CRITICAL(&subscriptionMux);
  userSubscribed = active;
  portEXIT_CRITICAL(&subscriptionMux);
  Log.println(active ? "[Telegram] Другий користувач активував сповіщення через /start."
                     : "[Telegram] Доставку другому користувачу призупинено до нового /start.");
  if (!saved) Log.println("[Telegram] Підписка діє лише в RAM: запис NVS не підтверджено.");
}

// Кореневий сертифікат Go Daddy G2, чинний до 31.12.2037.
// Джерело: https://certs.godaddy.com/repository/gdroot-g2.crt
// Якщо Telegram змінить центр сертифікації, довірений корінь потрібно оновити.
constexpr char TELEGRAM_ROOT_CA[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDxTCCAq2gAwIBAgIBADANBgkqhkiG9w0BAQsFADCBgzELMAkGA1UEBhMCVVMx
EDAOBgNVBAgTB0FyaXpvbmExEzARBgNVBAcTClNjb3R0c2RhbGUxGjAYBgNVBAoT
EUdvRGFkZHkuY29tLCBJbmMuMTEwLwYDVQQDEyhHbyBEYWRkeSBSb290IENlcnRp
ZmljYXRlIEF1dGhvcml0eSAtIEcyMB4XDTA5MDkwMTAwMDAwMFoXDTM3MTIzMTIz
NTk1OVowgYMxCzAJBgNVBAYTAlVTMRAwDgYDVQQIEwdBcml6b25hMRMwEQYDVQQH
EwpTY290dHNkYWxlMRowGAYDVQQKExFHb0RhZGR5LmNvbSwgSW5jLjExMC8GA1UE
AxMoR28gRGFkZHkgUm9vdCBDZXJ0aWZpY2F0ZSBBdXRob3JpdHkgLSBHMjCCASIw
DQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBAL9xYgjx+lk09xvJGKP3gElY6SKD
E6bFIEMBO4Tx5oVJnyfq9oQbTqC023CYxzIBsQU+B07u9PpPL1kwIuerGVZr4oAH
/PMWdYA5UXvl+TW2dE6pjYIT5LY/qQOD+qK+ihVqf94Lw7YZFAXK6sOoBJQ7Rnwy
DfMAZiLIjWltNowRGLfTshxgtDj6AozO091GB94KPutdfMh8+7ArU6SSYmlRJQVh
GkSBjCypQ5Yj36w6gZoOKcUcqeldHraenjAKOc7xiID7S13MMuyFYkMlNAJWJwGR
tDtwKj9useiciAF9n9T521NtYJ2/LOdYq7hfRvzOxBsDPAnrSTFcaUaz4EcCAwEA
AaNCMEAwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAQYwHQYDVR0OBBYE
FDqahQcQZyi27/a9BUFuIMGU2g/eMA0GCSqGSIb3DQEBCwUAA4IBAQCZ21151fmX
WWcDYfF+OwYxdS2hII5PZYe096acvNjpL9DbWu7PdIxztDhC2gV7+AJ1uP2lsdeu
9tfeE8tTEH6KRtGX+rcuKxGrkLAngPnon1rpN5+r5N9ss4UXnT3ZJE95kTXWXwTr
gIOrmgIttRD02JDHBHNA7XIloKmf7J6raBKZV8aPEjoJpL1E/QYVN8Gb5DKj7Tjo
2GTzLH4U/ALqn83/B2gX2yKQOC16jdFU8WnjXzPKej17CuPKf1855eJ1usV2GDPO
LPAvTK33sefOT6jEm0pUBsV/fdUID+Ic/n4XuKxe9tQWskMJDE32p2u0mYRlynqI
4uJEvlz36hz1
-----END CERTIFICATE-----
)PEM";

// Віднімання uint32_t дає правильну дельту навіть при переповненні millis().
// Виклик із loop() частіше ніж раз на 49,7 доби розширює час до 64 біт.
class UptimeClock {
 public:
  uint64_t update(uint32_t now) {
    total_ += static_cast<uint32_t>(now - previous_);
    previous_ = now;
    return total_;
  }

 private:
  uint32_t previous_ = 0;
  uint64_t total_ = 0;
};

enum class PowerState : uint8_t { Unknown, Absent, Present };
using EventType = NotificationText::EventType;

struct PowerEvent {
  uint32_t id = 0;
  EventType type = EventType::StartupPresent;
  uint64_t occurredAtMs = 0;
  PowerTiming::Period previousPeriod;
  bool previousPeriodAvailable = false;
  bool detectedAfterRestart = false;
};

class PowerMonitor {
 public:
  bool sample(uint32_t millivolts, uint64_t now, PowerEvent &event) {
    PowerState target = PowerState::Unknown;
    if (millivolts >= Config::POWER_ON_THRESHOLD_MV) {
      target = PowerState::Present;
    } else if (millivolts <= Config::POWER_OFF_THRESHOLD_MV) {
      target = PowerState::Absent;
    } else {
      // Усередині гістерезису залишаємо підтверджений стан.
      // На старті невизначена напруга не є підтвердженням жодного стану.
      target = stable_;
    }

    if (target == PowerState::Unknown || target == stable_) {
      candidate_ = PowerState::Unknown;
      return false;
    }
    if (candidate_ != target) {
      candidate_ = target;
      candidateSince_ = now;
      return false;
    }
    if (now - candidateSince_ < Config::POWER_DEBOUNCE_MS) {
      return false;
    }

    const PowerState previous = stable_;
    stable_ = target;
    stableSince_ = candidateSince_;
    candidate_ = PowerState::Unknown;
    event = PowerEvent{};
    event.occurredAtMs = candidateSince_;

    if (previous == PowerState::Unknown) {
      // Запуск від акумулятора: жодного вигаданого відключення чи тривалості.
      if (stable_ == PowerState::Absent) {
        return false;
      }
      event.type = EventType::StartupPresent;
      return true;
    }
    if (stable_ == PowerState::Absent) {
      event.type = EventType::PowerLost;
    } else {
      event.type = EventType::PowerRestored;
    }
    return true;
  }

  PowerState state() const { return stable_; }
  bool pending() const { return candidate_ != PowerState::Unknown; }
  uint64_t stableSince() const { return stableSince_; }

 private:
  PowerState stable_ = PowerState::Unknown;
  PowerState candidate_ = PowerState::Unknown;
  uint64_t candidateSince_ = 0;
  uint64_t stableSince_ = 0;
};

// Ця черга належить лише loop(). Між завданнями передаються копії через FreeRTOS.
class EventQueue {
 public:
  void push(const PowerEvent &event, bool protectHead) {
    if (count_ == Config::EVENT_QUEUE_CAPACITY) {
      // Зберігаємо подію, яку вже надсилають, і найсвіжішу зміну стану.
      erase(protectHead ? 1 : 0);
      ++dropped_;
      Log.printf("[Черга] Переповнення: втрачено стару подію; загалом: %" PRIu32 "\n", dropped_);
    }
    events_[count_++] = event;
  }

  void pop() { erase(0); }
  const PowerEvent &front() const { return events_[0]; }
  size_t size() const { return count_; }
  uint32_t dropped() const { return dropped_; }
  void clear() { count_ = 0; }

 private:
  void erase(size_t index) {
    if (index >= count_) return;
    for (size_t i = index + 1; i < count_; ++i) events_[i - 1] = events_[i];
    --count_;
  }

  PowerEvent events_[Config::EVENT_QUEUE_CAPACITY]{};
  size_t count_ = 0;
  uint32_t dropped_ = 0;
};

struct TelegramJob {
  uint8_t recipient = 0;
  PowerEvent event;
  uint64_t queuedAtMs = 0;
  uint32_t droppedEvents = 0;
  uint32_t previouslyReportedDrops = 0;
  PowerTiming::Clock clock;
};

enum class SendError : uint8_t { None, NoWifi, BeginFailed, Transport, Json, Api };

struct TelegramResult {
  uint8_t recipient = 0;
  uint32_t eventId = 0;
  bool success = false;
  bool deliveryUncertain = false;
  bool recipientUnavailable = false;
  SendError error = SendError::None;
  int httpCode = 0;
  int apiCode = 0;
  uint32_t retryAfterSeconds = 0;
  uint32_t reportedDrops = 0;
};

UptimeClock uptime;
PowerTiming::Clock wallClock;
PowerTiming::Timeline powerTimeline;
PowerMonitor power;
EventQueue events;
EventQueue userEvents;
struct DeliverySchedule {
  uint32_t retryDelayMs = Config::TELEGRAM_RETRY_MIN_MS;
  uint64_t nextAttemptMs = 0;
  uint32_t reportedDrops = 0;
};
DeliverySchedule delivery[2];
uint8_t activeRecipient = 0;
uint8_t nextRecipient = 0;
EventQueue &recipientQueue(uint8_t recipient) { return recipient == 0 ? events : userEvents; }
const char *recipientChat(uint8_t recipient) {
  return recipient == 0 ? Config::TELEGRAM_CHAT_ID : AccessConfig::USER_CHAT_ID;
}
bool recipientConfigured(uint8_t recipient) {
  if (recipient == 0) return strlen(Config::TELEGRAM_CHAT_ID) != 0;
  return TelegramAccess::privateId(AccessConfig::USER_CHAT_ID) != 0 &&
         TelegramAccess::privateId(AccessConfig::USER_CHAT_ID) != TelegramAccess::privateId(Config::TELEGRAM_CHAT_ID);
}
bool recipientEnabled(uint8_t recipient) {
  return recipientConfigured(recipient) && (recipient == 0 || userIsSubscribed());
}
size_t pendingEvents() { return events.size() + userEvents.size(); }
QueueHandle_t telegramJobs = nullptr;
QueueHandle_t telegramResults = nullptr;
bool wifiConfigured = false;
bool telegramConfigured = false;
bool telegramInFlight = false;
bool wifiConnected = false;
uint32_t lastWifiIp = 0;
bool sntpStarted = false;
bool timeReady = false;
uint32_t eventSequence = 0;
uint64_t nextTelegramAttemptMs = 0;
uint64_t lastWifiAttemptMs = 0;
uint8_t wifiNetwork = 0;
bool wifiAttemptWasConnected = false;
WifiFailover wifiFailover(strlen(Config::WIFI_SSID) != 0, false);
BackupWifi::Record activeBackupWifi;
uint32_t backupWifiRevision = 0;
uint64_t lastDiagnosticMs = 0;
uint32_t lastAdcSampleMs = 0;
uint32_t lastAdcMv = 0;
uint32_t lastAdcRaw = 0;
uint32_t sessionId = 0;
uint64_t lastSnapshotMs = 0;
uint32_t lastSentEvent = 0;
int lastTelegramHttp = 0;
int lastTelegramApi = 0;
bool lastTelegramFailed = false;
uint32_t unconfirmedEvents = 0;
char lastTelegramStatus[192] = "Спроб надсилання ще не було";
bool historyDirty = false;
uint64_t lastHistorySaveMs = 0;
uint64_t nextHistoryAttemptMs = 0;
PowerTiming::Period lastCompletedPeriod;
bool lastCompletedAvailable = false;
uint32_t lastCompletedState = 0;

const char *stateName(PowerState state) {
  switch (state) {
    case PowerState::Present: return "зовнішнє живлення є";
    case PowerState::Absent: return "зовнішнього живлення немає";
    default: return "початкове підтвердження";
  }
}

const char *resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "подача живлення";
    case ESP_RST_EXT: return "зовнішнє скидання";
    case ESP_RST_SW: return "програмне перезавантаження";
    case ESP_RST_PANIC: return "аварія програми";
    case ESP_RST_INT_WDT: return "сторожовий таймер переривань";
    case ESP_RST_TASK_WDT: return "сторожовий таймер завдання";
    case ESP_RST_WDT: return "сторожовий таймер";
    case ESP_RST_DEEPSLEEP: return "вихід із глибокого сну";
    case ESP_RST_BROWNOUT: return "просідання напруги живлення";
    case ESP_RST_SDIO: return "скидання SDIO";
    default: return "невідома причина";
  }
}

String durationText(uint64_t milliseconds) {
  const uint64_t seconds = milliseconds / 1000ULL;
  char text[128];
  if (seconds >= 3600) {
    snprintf(text, sizeof(text), "%" PRIu64 " год %" PRIu64 " хв %" PRIu64 " с",
             seconds / 3600ULL, (seconds / 60ULL) % 60ULL, seconds % 60ULL);
  } else if (seconds >= 60) {
    snprintf(text, sizeof(text), "%" PRIu64 " хв %" PRIu64 " с", seconds / 60ULL, seconds % 60ULL);
  } else {
    snprintf(text, sizeof(text), "%" PRIu64 " с", seconds);
  }
  return String(text);
}

String estimateText(const PowerTiming::Period &period, const PowerTiming::Clock &clock) {
  const PowerTiming::Estimate estimate = period.estimate(clock);
  switch (estimate.precision) {
    case PowerTiming::Precision::Exact:
      return durationText(estimate.minimumMs);
    case PowerTiming::Precision::Range:
      return String("приблизно від ") + durationText(estimate.minimumMs) + " до " +
             durationText(estimate.maximumMs) + " (є пропуск спостережень)";
    case PowerTiming::Precision::Minimum:
      return String("не менше ") + durationText(estimate.minimumMs) + "; повна тривалість невідома";
    default:
      return "невідомо: немає збереженого початку та достатніх спостережень";
  }
}

String eventText(const PowerEvent &event, const PowerTiming::Clock &clock) {
  char text[512];
  NotificationText::message(event.type, event.previousPeriod.estimate(clock),
                            event.previousPeriodAvailable, text, sizeof(text),
                            event.detectedAfterRestart || event.previousPeriod.crossesRestart);
  return String(text);
}

// Блокувальні DNS, TCP, TLS і HTTP виконуються лише в мережевому завданні.
// Під час очікування сокета FreeRTOS дає loop() продовжувати вимірювання.
TelegramResult telegramRequest(const char *method, JsonDocument &request, JsonDocument &response,
                               JsonDocument &filter) {
  TelegramResult result;
  if (WiFi.status() != WL_CONNECTED) {
    result.error = SendError::NoWifi;
    return result;
  }

  String body;
  serializeJson(request, body);

  WiFiClientSecure client;
  client.setCACert(TELEGRAM_ROOT_CA);
  client.setHandshakeTimeout(Config::TLS_HANDSHAKE_TIMEOUT_S);
  HTTPClient http;
  http.setConnectTimeout(Config::HTTP_CONNECT_TIMEOUT_MS);
  const bool sendingMessage = strcmp(method, "sendMessage") == 0;
  const uint16_t readTimeout = sendingMessage && Config::HTTP_READ_TIMEOUT_MS < TelegramDelivery::RESPONSE_TIMEOUT_MS
      ? TelegramDelivery::RESPONSE_TIMEOUT_MS : Config::HTTP_READ_TIMEOUT_MS;
  http.setTimeout(readTimeout);
  http.setReuse(false);
  http.useHTTP10(true);  // Дає звичайний потік JSON без chunked-кодування.
  const String url = String("https://api.telegram.org/bot") + Config::TELEGRAM_BOT_TOKEN + "/" + method;
  if (!http.begin(client, url)) {
    result.error = SendError::BeginFailed;
    return result;
  }
  http.addHeader("Content-Type", "application/json; charset=utf-8");
  result.httpCode = http.POST(body);
  if (result.httpCode <= 0) {
    result.error = SendError::Transport;
    result.deliveryUncertain = sendingMessage && TelegramDelivery::uncertainSend(result.httpCode, false);
    http.end();
    return result;
  }

  // Фільтр не зберігає весь об'єкт повідомлення та відбитий у відповіді текст.
  filter["ok"] = true;
  filter["error_code"] = true;
  filter["description"] = true;
  filter["parameters"]["retry_after"] = true;
  const DeserializationError jsonError = deserializeJson(
      response, http.getStream(), DeserializationOption::Filter(filter),
      DeserializationOption::NestingLimit(12));
  if (jsonError || !response["ok"].is<bool>()) {
    result.error = SendError::Json;
    result.deliveryUncertain = sendingMessage && TelegramDelivery::uncertainSend(result.httpCode, false);
  } else {
    result.apiCode = response["error_code"] | 0;
    result.retryAfterSeconds = response["parameters"]["retry_after"] | 0U;
    result.success = result.httpCode == HTTP_CODE_OK && response["ok"].is<bool>() &&
                     response["ok"].as<bool>();
    result.error = result.success ? SendError::None : SendError::Api;
    const char *description = response["description"] | "";
    result.recipientUnavailable = result.apiCode == 403 ||
        (result.apiCode == 400 && (strstr(description, "chat not found") != nullptr ||
                                  strstr(description, "user not found") != nullptr));
  }
  http.end();
  return result;
}

TelegramResult sendTelegram(const TelegramJob &job) {
  String text = eventText(job.event, job.clock);
  uint64_t utcMs = 0;
  if (job.clock.toUtc(PowerTiming::Moment::relative(job.event.occurredAtMs), utcMs)) {
    const time_t seconds = static_cast<time_t>(utcMs / 1000ULL);
    tm local{};
    char occurred[32];
    if (localtime_r(&seconds, &local) != nullptr && strftime(occurred, sizeof(occurred), "%d.%m %H:%M:%S", &local))
      text += String("\nЗафіксовано: ") + occurred + " (Київ).";
  }
  if (job.queuedAtMs - job.event.occurredAtMs >= Config::TELEGRAM_DELAY_NOTICE_MS)
    text += "\nПовідомлення надійшло із затримкою.";
  if (job.droppedEvents > job.previouslyReportedDrops)
    text += "\nЧастину попередніх подій пропущено.";
  JsonDocument request, response, filter;
  request["chat_id"] = recipientChat(job.recipient);
  request["text"] = text;
  TelegramResult result = telegramRequest("sendMessage", request, response, filter);
  result.recipient = job.recipient;
  result.eventId = job.event.id;
  result.reportedDrops = job.droppedEvents;
  return result;
}

String commandReply(TelegramAccess::Role role, const char *text, const DiagnosticStatus &status) {
  using TelegramAccess::Command;
  const Command command = TelegramAccess::command(role, text);
  if (command == Command::Denied) return "Ця команда доступна лише адміністратору.";
  if (command == Command::Identity)
    return role == TelegramAccess::Role::Admin ? "Ваша роль: адміністратор (власник)." : "Ваша роль: користувач.";
  if (command == Command::Status) {
    const char *icon = !status.powerKnown ? "⚪" : strcmp(status.power, "зовнішнє живлення є") == 0 ? "🟢" : "🔴";
    return String(icon) + " " + status.power + ".\nПоточний період: " + status.currentPeriod;
  }
  if (command == Command::Diagnostics) {
    char reply[768];
    snprintf(reply, sizeof(reply), "Адміністратор закріплений у конфігурації.\n"
             "Wi-Fi: %s; RSSI: %" PRId32 " дБм.\nNTP: %s; NVS: %s.\n"
             "Запуск: %" PRIu32 "; черга: %" PRIu32 "; пропущено: %" PRIu32 ".\n"
             "HTTP: %" PRId32 "; API: %" PRId32 ".\nДодатковий користувач: %s.\n"
             "Веб: http://%s/ (%s).\nmDNS: %s.\nПрошивка: %s.",
             status.wifiConnected ? "є" : "немає", status.rssi,
             status.timeReady ? "є" : "очікується", status.historyAvailable ? "є" : "недоступна",
             status.bootId, status.pendingEvents, status.droppedEvents, status.lastHttpCode,
             status.lastApiCode, recipientEnabled(1) ? "активний" : recipientConfigured(1) ? "очікує /start" : "ще не заданий",
             status.ip, status.webReady ? "працює" : "запускається",
             status.mdnsReady ? "запущено" : "очікується", status.firmwareVersion);
    return String(reply);
  }
  String help = "Команди:\n/status — стан електропостачання\n/whoami — ваша роль\n/help — довідка";
  if (role == TelegramAccess::Role::Admin) help += "\n/admin — діагностика адміністратора";
  return help;
}

// Виконується в тому самому мережевому завданні; ADC не чекає HTTPS.
// Offset зберігається лише в RAM. Команди тільки читають стан, тож повтор після скидання безпечний.
uint32_t pollTelegramCommands(int64_t &offset, uint32_t &retryAfterSeconds, bool &replied) {
  JsonDocument request, response, filter;
  request["offset"] = offset;
  request["limit"] = 4;
  request["timeout"] = 0;
  request["allowed_updates"].to<JsonArray>().add("message");
  filter["result"][0]["update_id"] = true;
  filter["result"][0]["message"]["from"]["id"] = true;
  filter["result"][0]["message"]["chat"]["id"] = true;
  filter["result"][0]["message"]["chat"]["type"] = true;
  filter["result"][0]["message"]["text"] = true;
  const TelegramResult result = telegramRequest("getUpdates", request, response, filter);
  if (!result.success) {
    retryAfterSeconds = result.retryAfterSeconds;
    Log.printf("[Telegram] Команди: HTTP=%d; API=%d.\n", result.httpCode, result.apiCode);
    return result.retryAfterSeconds > 5 ? result.retryAfterSeconds : 5;
  }
  for (JsonObject update : response["result"].as<JsonArray>()) {
    if (!update["update_id"].is<int64_t>()) continue;
    const int64_t id = update["update_id"].as<int64_t>();
    if (id < offset || id == INT64_MAX) continue;
    offset = id + 1;
    const JsonObject message = update["message"];
    const int64_t sender = message["from"]["id"] | int64_t(0);
    const int64_t chat = message["chat"]["id"] | int64_t(0);
    const auto role = TelegramAccess::role(sender, chat, message["chat"]["type"] | "",
                                           AccessConfig::ADMIN_USER_ID, AccessConfig::USER_CHAT_ID);
    // Стороннім чатам не відповідаємо і не розкриваємо стан пристрою.
    if (role == TelegramAccess::Role::None) continue;
    const char *text = message["text"] | "";
    if (*text != '/') continue;
    // Дозволяємо /status@botname і параметри /start без розширення доступу.
    char command[32];
    size_t length = strcspn(text, " @\r\n\t");
    if (length >= sizeof(command)) continue;
    memcpy(command, text, length);
    command[length] = '\0';
    if (role == TelegramAccess::Role::User && strcmp(command, "/start") == 0)
      setUserSubscribed(true);
    JsonDocument replyRequest, replyResponse, replyFilter;
    replyRequest["chat_id"] = chat;
    replyRequest["text"] = commandReply(role, command, diagnosticSnapshot.read());
    const TelegramResult sent = telegramRequest("sendMessage", replyRequest, replyResponse, replyFilter);
    replied = true;
    retryAfterSeconds = sent.retryAfterSeconds;
    if (!sent.success && !sent.deliveryUncertain) {
      // Поточне оновлення ще не підтверджене getUpdates: повторимо відповідь після збою.
      offset = id;
      Log.printf("[Telegram] Відповідь на команду: HTTP=%d; API=%d.\n", sent.httpCode, sent.apiCode);
      return sent.retryAfterSeconds > 5 ? sent.retryAfterSeconds : 5;
    }
    if (sent.deliveryUncertain)
      Log.println("[Telegram] Відповідь на команду могла бути доставлена; повторного sendMessage не буде.");
    break;  // Одна відповідь за опитування; події живлення мають пріоритет.
  }
  return 5;
}

void telegramTask(void *) {
  TelegramJob job;
  int64_t offset = 0;
  uint32_t lastPollMs = 0;
  uint32_t pollDelayMs = TelegramDelivery::COMMAND_POLL_INTERVAL_MS;
  UptimeClock networkClock;
  uint64_t nextNetworkSendMs = 0;
  for (;;) {
    // Єдиний ліміт для сповіщень і відповідей на команди, включно з retry_after.
    if (networkClock.update(millis()) < nextNetworkSendMs) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (xQueueReceive(telegramJobs, &job, pdMS_TO_TICKS(100)) == pdTRUE) {
      const TelegramResult result = sendTelegram(job);
      if (job.recipient == 1 && result.recipientUnavailable) setUserSubscribed(false);
      const uint64_t waitMs = static_cast<uint64_t>(result.retryAfterSeconds) * 1000ULL;
      nextNetworkSendMs = networkClock.update(millis()) +
          (waitMs > Config::TELEGRAM_SEND_INTERVAL_MS ? waitMs : Config::TELEGRAM_SEND_INTERVAL_MS);
      // Є лише одна поточна спроба; місце під її результат гарантовано.
      xQueueSend(telegramResults, &result, portMAX_DELAY);
      continue;
    }
    const DiagnosticStatus status = diagnosticSnapshot.read();
    if (status.wifiConnected && status.timeReady && !diagnosticWeb.otaBusy() &&
        TelegramAccess::privateId(AccessConfig::ADMIN_USER_ID) != 0 &&
        static_cast<uint32_t>(millis() - lastPollMs) >= pollDelayMs) {
      uint32_t retryAfterSeconds = 0;
      bool replied = false;
      const uint64_t delayMs = static_cast<uint64_t>(pollTelegramCommands(offset, retryAfterSeconds, replied)) * 1000ULL;
      const uint64_t waitMs = static_cast<uint64_t>(retryAfterSeconds) * 1000ULL;
      if (replied || waitMs != 0) nextNetworkSendMs = networkClock.update(millis()) +
          (waitMs > Config::TELEGRAM_SEND_INTERVAL_MS ? waitMs : Config::TELEGRAM_SEND_INTERVAL_MS);
      pollDelayMs = delayMs > 3600000 ? 3600000 :
          (delayMs < TelegramDelivery::COMMAND_POLL_INTERVAL_MS ? TelegramDelivery::COMMAND_POLL_INTERVAL_MS
                                                              : static_cast<uint32_t>(delayMs));
      lastPollMs = millis();
    }
  }
}

void samplePower(uint32_t now32, uint64_t now) {
  if (static_cast<uint32_t>(now32 - lastAdcSampleMs) < Config::ADC_SAMPLE_INTERVAL_MS) return;
  lastAdcSampleMs = now32;
  uint32_t sumMv = 0;
  uint32_t sumRaw = 0;
  for (uint8_t i = 0; i < Config::ADC_SAMPLES; ++i) {
    sumMv += analogReadMilliVolts(Config::ADC_PIN);
    sumRaw += analogRead(Config::ADC_PIN);
  }
  lastAdcMv = sumMv / Config::ADC_SAMPLES;
  lastAdcRaw = sumRaw / Config::ADC_SAMPLES;

  const PowerState previous = power.state();
  const bool wasPending = power.pending();
  PowerEvent event;
  bool notify = power.sample(lastAdcMv, now, event);
  if (previous != power.state()) {
    const PowerTiming::Change change = powerTimeline.transition(
        static_cast<uint32_t>(power.state()), power.stableSince(), HistoryConfig::CLOCK_MARGIN_MS);
    if (change.changed) {
      event.type = power.state() == PowerState::Absent ? EventType::PowerLost : EventType::PowerRestored;
      event.occurredAtMs = power.stableSince();
      event.previousPeriod = change.previousPeriod;
      event.previousPeriodAvailable = true;
      event.detectedAfterRestart = change.afterRestart;
      lastCompletedPeriod = change.previousPeriod;
      lastCompletedState = change.previousState;
      lastCompletedAvailable = true;
      notify = true;
    }
    historyDirty = true;
  }
  const bool strongObservation = !power.pending() &&
      ((power.state() == PowerState::Present && lastAdcMv >= Config::POWER_ON_THRESHOLD_MV) ||
       (power.state() == PowerState::Absent && lastAdcMv <= Config::POWER_OFF_THRESHOLD_MV));
  if (strongObservation) {
    powerTimeline.observed(now);
  }
  if (notify) {
    event.id = ++eventSequence;
    for (uint8_t recipient = 0; recipient < 2; ++recipient) {
      if (recipientEnabled(recipient))
        recipientQueue(recipient).push(event, telegramInFlight && activeRecipient == recipient);
    }
    Log.printf("[Подія %" PRIu32 "] %s\n", event.id, eventText(event, wallClock).c_str());
    if (event.detectedAfterRestart) {
      Log.printf("[Історія] Зміну відновлено після перезапуску. Межі тривалості: %s\n",
                 estimateText(event.previousPeriod, wallClock).c_str());
    }
  }
  if (previous != power.state()) {
    Log.printf("[Живлення] Підтверджено: %s; ADC=%" PRIu32 " мВ\n",
                  stateName(power.state()), lastAdcMv);
  } else if (!wasPending && power.pending()) {
    Log.printf("[ADC] Початок підтвердження: %" PRIu32 " мВ; стабільність потрібна %" PRIu32 " мс\n",
               lastAdcMv, Config::POWER_DEBOUNCE_MS);
  } else if (wasPending && !power.pending()) {
    Log.printf("[ADC] Зміну скасовано: сигнал повернувся до стану або гістерезису; ADC=%" PRIu32 " мВ\n",
               lastAdcMv);
  }
}

void beginWifiAttempt(uint8_t network, uint64_t now) {
  wifiNetwork = network;
  lastWifiAttemptMs = now;
  wifiAttemptWasConnected = false;
  WiFi.disconnect(false, false);
  WiFi.begin(network == 0 ? Config::WIFI_SSID : activeBackupWifi.ssid,
             network == 0 ? Config::WIFI_PASSWORD : activeBackupWifi.password);
  Log.printf("[Wi-Fi] Спроба: %s мережа.\n", network == 0 ? "основна" : "резервна");
}

void serviceWifi(uint64_t now) {
  const auto backup = backupWifiSettings.read();
  if (backup.revision != backupWifiRevision) {
    activeBackupWifi = backup.record;
    backupWifiRevision = backup.revision;
    wifiConfigured = strlen(Config::WIFI_SSID) != 0 || activeBackupWifi.enabled;
    wifiFailover = WifiFailover(strlen(Config::WIFI_SSID) != 0, activeBackupWifi.enabled);
    Log.println("[Wi-Fi] Резервні налаштування оновлено; застосуються при наступному підключенні.");
  }
  const bool connected = WiFi.status() == WL_CONNECTED;
  const uint32_t currentIp = connected ? static_cast<uint32_t>(WiFi.localIP()) : 0;
  if (connected != wifiConnected || (connected && currentIp != lastWifiIp)) {
    wifiConnected = connected;
    lastWifiIp = currentIp;
    if (connected) {
      wifiAttemptWasConnected = true;
      Log.printf("[Wi-Fi] Підключено; IP=%s; RSSI=%d дБм\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI());
      if (diagnosticWeb.begin()) {
        Log.printf("[Журнал] Заплановано запуск: http://%s/ з телефона в домашній Wi-Fi-мережі.\n",
                   WiFi.localIP().toString().c_str());
      } else {
        Log.println("[Журнал] Не вдалося запустити HTTP-сервер; Serial та Telegram працюють далі.");
      }
      if (!sntpStarted) {
        // Отримання часу асинхронне; опитування ADC продовжується.
        configTzTime(TimeConfig::POSIX_TZ, Config::NTP_SERVER_1, Config::NTP_SERVER_2);
        sntpStarted = true;
        Log.println("[Час] Запущено SNTP для перевірки TLS.");
      }
    } else {
      // Після втрати зв'язку починаємо нову спробу одразу, з основної мережі.
      lastWifiAttemptMs = now >= Config::WIFI_RETRY_INTERVAL_MS ? now - Config::WIFI_RETRY_INTERVAL_MS : 0;
      diagnosticWeb.disconnected();
      Log.printf("[Wi-Fi] Зв'язок втрачено; статус=%d. Події залишаються в черзі.\n", WiFi.status());
    }
  }
  if (wifiConfigured && !connected && !diagnosticWeb.otaBusy() &&
      (wifiAttemptWasConnected || now - lastWifiAttemptMs >= Config::WIFI_RETRY_INTERVAL_MS)) {
    beginWifiAttempt(wifiFailover.retry(wifiNetwork, wifiAttemptWasConnected), now);
  }

  // Не використовуємо блокувальний getLocalTime(). Потрібне саме підтвердження SNTP.
  if (sntpStarted && !timeReady && sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
    timeval tv{};
    gettimeofday(&tv, nullptr);
    if (tv.tv_sec >= 1704067200) {
      wallClock = PowerTiming::Clock(static_cast<uint64_t>(tv.tv_sec) * 1000ULL + tv.tv_usec / 1000ULL, now, true);
      timeReady = true;
      historyDirty = true;
      Log.println("[Час] SNTP синхронізовано; дозволено TLS та зіставлення часових меж між запусками.");
    }
  }
}

void servicePowerHistory(uint64_t now) {
  if (!restartHistory.available() || !powerTimeline.initialized() || power.pending() ||
      diagnosticWeb.otaBusy() || now < nextHistoryAttemptMs) return;
  if (!HistoryConfig::checkpointDue(historyDirty, now, lastHistorySaveMs)) return;
  const PowerTiming::SavedTiming timing = powerTimeline.checkpoint(wallClock);
  if (restartHistory.save(static_cast<uint32_t>(power.state()), now, lastAdcMv,
                          static_cast<uint32_t>(pendingEvents()), timing)) {
    lastHistorySaveMs = now;
    historyDirty = false;
    nextHistoryAttemptMs = 0;
    Log.printf("[Історія] Контрольний запис збережено; UTC=%s; спостережено не менше %" PRIu64 " с.\n",
               wallClock.ready ? "є" : "очікується", timing.observedMinimumMs / 1000ULL);
  } else {
    nextHistoryAttemptMs = now + 5000;
    Log.println("[Історія] Помилка запису NVS; повтор через 5 с.");
  }
}

const char *sendErrorName(SendError error) {
  switch (error) {
    case SendError::NoWifi: return "Wi-Fi відсутній";
    case SendError::BeginFailed: return "не вдалося створити HTTPS-запит";
    case SendError::Transport: return "помилка DNS, TCP, TLS або тайм-аут";
    case SendError::Json: return "неповна або некоректна відповідь JSON";
    case SendError::Api: return "Telegram відхилив запит";
    default: return "помилок немає";
  }
}

void serviceTelegram(uint64_t now) {
  if (!telegramConfigured) return;
  TelegramResult result;
  if (xQueueReceive(telegramResults, &result, 0) == pdTRUE) {
    telegramInFlight = false;
    if (activeRecipient == 0) {
      lastTelegramHttp = result.httpCode;
      lastTelegramApi = result.apiCode;
      lastTelegramFailed = !result.success;
    }
    EventQueue &queue = recipientQueue(activeRecipient);
    DeliverySchedule &schedule = delivery[activeRecipient];
    if (result.recipient != activeRecipient || queue.size() == 0 || queue.front().id != result.eventId) {
      Log.println("[Telegram] Порушено відповідність події та результату; надсилання зупинено.");
      telegramConfigured = false;
      return;
    }
    if (result.success || result.deliveryUncertain) {
      if (result.success) {
        schedule.reportedDrops = result.reportedDrops;
        if (activeRecipient == 0) {
          lastSentEvent = result.eventId;
          snprintf(lastTelegramStatus, sizeof(lastTelegramStatus), "Подію %" PRIu32 " доставлено", result.eventId);
        }
        Log.printf("[Telegram] Подію %" PRIu32 " доставлено адресату %u; HTTP=%d\n", result.eventId,
                   static_cast<unsigned>(activeRecipient + 1), result.httpCode);
      } else {
        if (activeRecipient == 0) {
          ++unconfirmedEvents;
          snprintf(lastTelegramStatus, sizeof(lastTelegramStatus), "Доставка події %" PRIu32 " не підтверджена; без повтору, щоб уникнути дубля", result.eventId);
        }
        Log.printf("[Telegram] Подія %" PRIu32 ", адресат %u: відповідь втрачена; доставка можлива, повтор вимкнено. HTTP=%d\n",
                   result.eventId, static_cast<unsigned>(activeRecipient + 1), result.httpCode);
      }
      queue.pop();
      schedule.retryDelayMs = Config::TELEGRAM_RETRY_MIN_MS;
      schedule.nextAttemptMs = now + Config::TELEGRAM_SEND_INTERVAL_MS;
      nextTelegramAttemptMs = now + Config::TELEGRAM_SEND_INTERVAL_MS;
    } else {
      if (activeRecipient == 0)
        snprintf(lastTelegramStatus, sizeof(lastTelegramStatus), "%s", sendErrorName(result.error));
      // retry_after не обмежуємо звичайною стелею повторів: поважаємо ліміт Telegram.
      const uint64_t serverWaitMs = static_cast<uint64_t>(result.retryAfterSeconds) * 1000ULL;
      const uint64_t waitMs = serverWaitMs > schedule.retryDelayMs ? serverWaitMs : schedule.retryDelayMs;
      schedule.nextAttemptMs = now + waitMs;
      // retry_after може стосуватися всього бота; звичайна помилка — лише адресата.
      nextTelegramAttemptMs = now + (serverWaitMs > Config::TELEGRAM_SEND_INTERVAL_MS
                                         ? serverWaitMs : Config::TELEGRAM_SEND_INTERVAL_MS);
      const uint64_t doubled = static_cast<uint64_t>(schedule.retryDelayMs) * 2ULL;
      schedule.retryDelayMs = doubled > Config::TELEGRAM_RETRY_MAX_MS
                         ? Config::TELEGRAM_RETRY_MAX_MS : static_cast<uint32_t>(doubled);
      Log.printf("[Telegram] Подія %" PRIu32 ": %s; HTTP=%d; API=%d; повтор через %" PRIu64 " мс\n",
                    result.eventId, sendErrorName(result.error), result.httpCode, result.apiCode, waitMs);
      if (result.apiCode == 400 || result.apiCode == 401 || result.apiCode == 403) {
        Log.println("[Telegram] Перевірте токен, chat_id, запуск бота та дозвіл на повідомлення.");
      }
    }
  }
  if (!userIsSubscribed() && !telegramInFlight) userEvents.clear();
  if (telegramInFlight || pendingEvents() == 0 || !wifiConnected || !timeReady ||
      now < nextTelegramAttemptMs || diagnosticWeb.otaBusy()) return;

  uint8_t selected = 2;
  for (uint8_t i = 0; i < 2; ++i) {
    const uint8_t candidate = (nextRecipient + i) % 2;
    if (recipientEnabled(candidate) && recipientQueue(candidate).size() != 0 &&
        now >= delivery[candidate].nextAttemptMs) { selected = candidate; break; }
  }
  if (selected == 2) return;
  EventQueue &queue = recipientQueue(selected);
  TelegramJob job;
  job.recipient = selected;
  job.event = queue.front();
  job.queuedAtMs = now;
  job.droppedEvents = queue.dropped();
  job.previouslyReportedDrops = delivery[selected].reportedDrops;
  job.clock = wallClock;
  if (xQueueSend(telegramJobs, &job, 0) == pdTRUE) {
    telegramInFlight = true;
    activeRecipient = selected;
    nextRecipient = (selected + 1) % 2;
    Log.printf("[Telegram] Спроба надсилання події %" PRIu32 "; адресат=%u; у черзі: %u\n",
                  job.event.id, static_cast<unsigned>(selected + 1), static_cast<unsigned>(pendingEvents()));
  }
}

void printDiagnostics(uint64_t now) {
  if (now - lastDiagnosticMs < Config::SERIAL_DIAGNOSTIC_INTERVAL_MS) return;
  lastDiagnosticMs = now;
  Log.printf("[Діагностика] Час=%" PRIu64 " с; ADC=%" PRIu32 " мВ, код=%" PRIu32
                "; %s; підтвердження=%s; Wi-Fi=%d; час TLS=%s; черга=%u/%u; втрачено=%" PRIu32
                "; вільна RAM=%u; причина запуску=%s (%d)\n",
                now / 1000ULL, lastAdcMv, lastAdcRaw, stateName(power.state()),
                power.pending() ? "очікується" : "немає", WiFi.status(),
                timeReady ? "готовий" : "очікується", static_cast<unsigned>(pendingEvents()),
                static_cast<unsigned>(Config::EVENT_QUEUE_CAPACITY * (recipientEnabled(1) ? 2 : 1)),
                events.dropped() + userEvents.dropped(), ESP.getFreeHeap(),
                resetReasonName(esp_reset_reason()), static_cast<int>(esp_reset_reason()));
}

void updateDiagnosticSnapshot(uint64_t now) {
  if (now - lastSnapshotMs < 1000 && lastSnapshotMs != 0) return;
  lastSnapshotMs = now;
  DiagnosticStatus status;
  status.sessionId = sessionId;
  status.bootId = restartHistory.bootId();
  status.uptimeMs = now;
  status.adcMv = lastAdcMv;
  status.adcRaw = lastAdcRaw;
  status.offThresholdMv = Config::POWER_OFF_THRESHOLD_MV;
  status.onThresholdMv = Config::POWER_ON_THRESHOLD_MV;
  status.debounceMs = Config::POWER_DEBOUNCE_MS;
  status.pending = power.pending();
  status.powerKnown = power.state() != PowerState::Unknown;
  status.pendingEvents = static_cast<uint32_t>(pendingEvents());
  status.droppedEvents = events.dropped() + userEvents.dropped();
  status.freeHeap = ESP.getFreeHeap();
  status.wifiConnected = wifiConnected;
  status.webReady = diagnosticWeb.ready();
  status.mdnsReady = diagnosticWeb.mdnsReady();
  status.wifiNetwork = wifiNetwork;
  const auto backup = backupWifiSettings.read();
  status.backupWifiConfigured = backup.record.enabled;
  status.backupWifiStored = backup.stored;
  status.rssi = wifiConnected ? WiFi.RSSI() : 0;
  status.timeReady = timeReady;
  status.telegramConfigured = telegramConfigured;
  status.telegramInFlight = telegramInFlight;
  status.lastSentEvent = lastSentEvent;
  status.unconfirmedEvents = unconfirmedEvents;
  status.userSubscribed = userIsSubscribed();
  status.lastHttpCode = lastTelegramHttp;
  status.lastApiCode = lastTelegramApi;
  status.nextAttemptInMs = nextTelegramAttemptMs > now ? nextTelegramAttemptMs - now : 0;
  status.historyAvailable = restartHistory.available();
  status.previousValid = restartHistory.previousValid();
  status.historyIntervalMs = HistoryConfig::CHECKPOINT_INTERVAL_MS;
  status.historyAgeMs = lastHistorySaveMs != 0 ? now - lastHistorySaveMs : now;
  status.historyClockReady = wallClock.ready;
  status.storedTimingValid = restartHistory.currentValid();
  if (status.storedTimingValid) {
    const PowerCheckpoint &stored = restartHistory.current();
    status.storedBoot = stored.bootId;
    status.storedUptimeMs = stored.uptimeMs;
    status.storedStartEarliestUtcMs = stored.timing.startEarliestUtcMs;
    status.storedStartLatestUtcMs = stored.timing.startLatestUtcMs;
    status.storedObservedUtcMs = stored.timing.lastObservedUtcMs;
    status.storedMinimumMs = stored.timing.observedMinimumMs;
    status.historySavedThisBoot = stored.bootId == restartHistory.bootId();
    snprintf(status.storedPower, sizeof(status.storedPower), "%s", stateName(static_cast<PowerState>(stored.state)));
  }
  if (powerTimeline.initialized()) {
    const String description = estimateText(powerTimeline.currentPeriod(now), wallClock);
    snprintf(status.currentPeriod, sizeof(status.currentPeriod), "%s", description.c_str());
    const PowerTiming::SavedTiming timing = powerTimeline.checkpoint(wallClock);
    status.periodStartEarliestUtcMs = timing.startEarliestUtcMs;
    status.periodStartLatestUtcMs = timing.startLatestUtcMs;
    status.lastObservedUtcMs = timing.lastObservedUtcMs;
  }
  if (lastCompletedAvailable) {
    const String description = String(lastCompletedState == 2 ? "Із живленням: " : "Без живлення: ") +
                               estimateText(lastCompletedPeriod, wallClock);
    snprintf(status.lastPeriod, sizeof(status.lastPeriod), "%s", description.c_str());
  }
  if (status.previousValid) {
    const PowerCheckpoint &previous = restartHistory.previous();
    status.previousBoot = previous.bootId;
    status.previousAdcMv = previous.adcMv;
    status.previousUptimeMs = previous.uptimeMs;
    status.previousPendingEvents = previous.queuedEvents;
    snprintf(status.previousPower, sizeof(status.previousPower), "%s", stateName(static_cast<PowerState>(previous.state)));
  }
  snprintf(status.power, sizeof(status.power), "%s", stateName(power.state()));
  snprintf(status.resetReason, sizeof(status.resetReason), "%s", resetReasonName(esp_reset_reason()));
  snprintf(status.ip, sizeof(status.ip), "%s", WiFi.localIP().toString().c_str());
  const char *telegramState = !telegramConfigured ? "Надсилання не налаштовано" :
      !wifiConnected ? "Очікується Wi-Fi" : !timeReady ? "Очікується час для TLS" :
      telegramInFlight ? "Надсилання…" : lastTelegramFailed ? lastTelegramStatus :
      pendingEvents() != 0 ? "Подія очікує надсилання" : lastTelegramStatus;
  snprintf(status.telegramStatus, sizeof(status.telegramStatus), "%s", telegramState);
  diagnosticSnapshot.update(status);
}

}  // Внутрішні компоненти прошивки.

void setup() {
  Serial.begin(115200);
  sessionId = esp_random();
  Log.setTime(millis());
  userSubscription.begin(TelegramAccess::privateId(AccessConfig::USER_CHAT_ID));
  userSubscribed = userSubscription.active();
  backupWifiSettings.begin(Config::WIFI_BACKUP_SSID, Config::WIFI_BACKUP_PASSWORD);
  const auto backup = backupWifiSettings.read();
  activeBackupWifi = backup.record;
  backupWifiRevision = backup.revision;
  wifiFailover = WifiFailover(strlen(Config::WIFI_SSID) != 0, activeBackupWifi.enabled);
  restartHistory.begin();
  if (restartHistory.previousValid()) {
    powerTimeline.restore(restartHistory.previous().state, restartHistory.previous().timing);
  }
  // Не очікуємо підключення Serial Monitor: автономний запуск має працювати без USB-хоста.
  const esp_reset_reason_t resetReason = esp_reset_reason();
  Log.printf("\n[Запуск] Монітор домашнього електропостачання. Причина: %s (%d)\n",
                resetReasonName(resetReason), static_cast<int>(resetReason));
  Log.println("[Запуск] Час відключення та черга починаються заново після кожного перезапуску.");
  Log.printf("[Запуск] Номер %" PRIu32 "; попередній контрольний запис: %s\n",
             restartHistory.bootId(), restartHistory.previousValid() ? "є" : "немає");
  if (restartHistory.previousValid()) {
    Log.printf("[NVS] Попередній запуск %" PRIu32 ": %s; ADC=%" PRIu32 " мВ; час запису=%" PRIu64 " мс\n",
               restartHistory.previous().bootId,
               stateName(static_cast<PowerState>(restartHistory.previous().state)),
               restartHistory.previous().adcMv, restartHistory.previous().uptimeMs);
  } else if (!restartHistory.available()) {
    Log.println("[NVS] Історія недоступна; відновлення стану після скидання вимкнено.");
  }

  pinMode(Config::ADC_PIN, INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(Config::ADC_PIN, ADC_11db);
  // Перший вимір виконується до запуску Wi-Fi; стан підтверджується протягом 2 с.
  const uint32_t now32 = millis();
  lastAdcSampleMs = now32 - Config::ADC_SAMPLE_INTERVAL_MS;
  samplePower(now32, uptime.update(now32));

  wifiConfigured = strlen(Config::WIFI_SSID) != 0 || activeBackupWifi.enabled;
  telegramConfigured = strlen(Config::TELEGRAM_BOT_TOKEN) != 0 &&
                       (recipientConfigured(0) || recipientConfigured(1));
  if (telegramConfigured) {
    telegramJobs = xQueueCreate(1, sizeof(TelegramJob));
    telegramResults = xQueueCreate(1, sizeof(TelegramResult));
    if (telegramJobs == nullptr || telegramResults == nullptr ||
        xTaskCreate(telegramTask, "telegram", Config::TELEGRAM_TASK_STACK_BYTES,
                    nullptr, 1, nullptr) != pdPASS) {
      telegramConfigured = false;
      if (telegramJobs != nullptr) vQueueDelete(telegramJobs);
      if (telegramResults != nullptr) vQueueDelete(telegramResults);
      telegramJobs = nullptr;
      telegramResults = nullptr;
      Log.println("[Telegram] Недостатньо пам'яті для мережевого завдання; ADC продовжує працювати.");
    }
  }
  if (!telegramConfigured) {
    Log.println("[Telegram] Надсилання вимкнено. Перевірте include/config.h. Події видно через Serial.");
  }
  Log.println(diagnosticWeb.otaEnabled() ? "[OTA] Оновлення через вебсторінку увімкнено з паролем."
                                       : "[OTA] Оновлення вимкнено. Задайте пароль у config.ota.h.");
  if (wifiConfigured) {
    WiFi.persistent(false);
    WiFi.setHostname("esp-light");
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);  // Повторами керує наш автомат із двома мережами.
    // Не є гарантією проти автоматичного вимкнення MH-CD42 при малому навантаженні.
    WiFi.setSleep(false);
    beginWifiAttempt(wifiFailover.first(), uptime.update(millis()));
    Log.println("[Wi-Fi] Розпочато підключення без очікування у циклі.");
  } else {
    Log.println("[Wi-Fi] SSID не задано; доступна автономна перевірка ADC.");
  }
  updateDiagnosticSnapshot(uptime.update(millis()));
}

void loop() {
  const uint32_t now32 = millis();
  const uint64_t now = uptime.update(now32);
  Log.setTime(now);
  samplePower(now32, now);
  serviceWifi(now);
  servicePowerHistory(now);
  serviceTelegram(now);
  printDiagnostics(now);
  updateDiagnosticSnapshot(now);
  diagnosticWeb.pollOta();
  // Передаємо процесор системним завданням; немає тривалих delay() чи циклів очікування.
  delay(1);
}
