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
#include "telegram_users_runtime.h"
#include "power_outbox.h"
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
TelegramUserSettings telegramUsers;
DiagnosticWeb diagnosticWeb(Log, diagnosticSnapshot, backupWifiSettings, telegramUsers);
RestartHistory restartHistory;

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

constexpr size_t TELEGRAM_BATCH_SIZE = 4;
struct TelegramJob {
  uint8_t recipient = 0;
  char chat[40]{};
  PowerEvent events[TELEGRAM_BATCH_SIZE];
  bool possibleRepeat[TELEGRAM_BATCH_SIZE]{};
  size_t count = 0;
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
PowerOutbox<Config::EVENT_QUEUE_CAPACITY> outbox;
struct DeliverySchedule {
  uint32_t retryDelayMs = Config::TELEGRAM_RETRY_MIN_MS;
  uint64_t nextAttemptMs = 0;
  uint32_t reportedDrops = 0;
};
DeliverySchedule delivery[TelegramUsers::RECIPIENTS];
struct Recipient { char chat[40]{}; uint64_t identity = 0; bool enabled = false; };
Recipient recipients[TelegramUsers::RECIPIENTS];
uint32_t usersRevision = UINT32_MAX;
uint8_t activeRecipient = 0;
uint8_t nextRecipient = 0;
uint32_t activeThroughId = 0;
bool recipientEnabled(uint8_t recipient) { return recipients[recipient].enabled; }
size_t pendingEvents() { return outbox.pendingTotal(); }
// Викликається лише loop і до початку нової доставки. Індекси користувачів стабільні.
void refreshRecipients() {
  const auto settings = telegramUsers.read();
  if (settings.revision == usersRevision) return;
  usersRevision = settings.revision;
  snprintf(recipients[0].chat, sizeof(recipients[0].chat), "%s", AccessConfig::ADMIN_USER_ID);
  recipients[0].enabled = TelegramAccess::privateId(recipients[0].chat) != 0;
  recipients[0].identity = PowerOutbox<>::identity(recipients[0].chat);
  for (size_t i = 0; i < TelegramUsers::CAPACITY; ++i) {
    const auto &user = settings.record.users[i];
    auto &recipient = recipients[i + 1];
    recipient.chat[0] = '\0';
    if (user.id) snprintf(recipient.chat, sizeof(recipient.chat), "%" PRId64, user.id);
    recipient.enabled = TelegramUsers::active(user);
    recipient.identity = PowerOutbox<>::identity(recipient.chat, user.generation);
  }
  for (size_t i = 0; i < TelegramUsers::RECIPIENTS; ++i) {
    outbox.bind(i, recipients[i].identity);
    if (!recipients[i].enabled) outbox.disable(i);
    delivery[i].nextAttemptMs = 0;
  }
}
QueueHandle_t telegramJobs = nullptr;
QueueHandle_t telegramResults = nullptr;
bool wifiConfigured = false;
bool telegramConfigured = false;
bool telegramInFlight = false;
bool wifiConnected = false;
uint32_t lastWifiIp = 0;
bool sntpStarted = false;
bool timeReady = false;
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
  NotificationText::message(event.type, event.estimate(clock),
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
  String text;
  for (size_t i = 0; i < job.count; ++i) {
    const auto &event = job.events[i];
    if (i) text += "\n\n";
    text += eventText(event, job.clock);
    text += String("\nПодія №") + event.id + ".";
    uint64_t utcMs = 0;
    if (event.utc(job.clock, utcMs)) {
      const time_t seconds = static_cast<time_t>(utcMs / 1000ULL);
      tm local{};
      char occurred[32];
      if (localtime_r(&seconds, &local) != nullptr && strftime(occurred, sizeof(occurred), "%d.%m %H:%M:%S", &local))
        text += String("\nЗафіксовано: ") + occurred + " (Київ).";
    }
    if (event.restoredFromStorage || job.queuedAtMs - event.occurredAtMs >= Config::TELEGRAM_DELAY_NOTICE_MS)
      text += "\nПовідомлення із збереженого журналу або із затримкою.";
    if (job.possibleRepeat[i])
      text += "\nМожливий повтор: попередню доставку не вдалося підтвердити.";
  }
  if (job.droppedEvents > job.previouslyReportedDrops)
    text += "\nЧастину попередніх подій пропущено: журнал був переповнений.";
  JsonDocument request, response, filter;
  request["chat_id"] = job.chat;
  request["text"] = text;
  TelegramResult result = telegramRequest("sendMessage", request, response, filter);
  result.recipient = job.recipient;
  result.eventId = job.events[job.count - 1].id;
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
             "HTTP: %" PRId32 "; API: %" PRId32 ".\nЗвичайних користувачів: %" PRIu32 ".\n"
             "Веб: http://%s/ (%s).\nmDNS: %s.\nПрошивка: %s.",
             status.wifiConnected ? "є" : "немає", status.rssi,
             status.timeReady ? "є" : "очікується", status.historyAvailable ? "є" : "недоступна",
             status.bootId, status.pendingEvents, status.droppedEvents, status.lastHttpCode,
             status.lastApiCode, status.enabledUsers,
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
    auto role = TelegramAccess::role(sender, chat, message["chat"]["type"] | "",
                                    AccessConfig::ADMIN_USER_ID, "");
    if (role == TelegramAccess::Role::None && sender == chat && sender > 0 &&
        strcmp(message["chat"]["type"] | "", "private") == 0) {
      for (const auto &user : telegramUsers.read().record.users)
        if (user.id == sender && user.enabled) role = TelegramAccess::Role::User;
    }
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
    if (role == TelegramAccess::Role::User && strcmp(command, "/start") == 0) {
      const auto saved = telegramUsers.update(TelegramUsers::Operation::Start, sender);
      if (saved != TelegramUsers::Result::Saved && saved != TelegramUsers::Result::Unchanged) {
        Log.println("[Telegram] Активацію користувача не збережено; /start не підтверджено.");
        offset = id;
        return 5;
      }
    }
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
      if (job.recipient != 0 && result.recipientUnavailable)
        telegramUsers.update(TelegramUsers::Operation::Enable, TelegramAccess::privateId(job.chat), false);
      const uint64_t waitMs = static_cast<uint64_t>(result.retryAfterSeconds) * 1000ULL;
      nextNetworkSendMs = networkClock.update(millis()) +
          (waitMs > Config::TELEGRAM_SEND_INTERVAL_MS ? waitMs : Config::TELEGRAM_SEND_INTERVAL_MS);
      // Є лише одна поточна спроба; місце під її результат гарантовано.
      xQueueSend(telegramResults, &result, portMAX_DELAY);
      continue;
    }
    const DiagnosticStatus status = diagnosticSnapshot.read();
    if (status.wifiConnected && status.timeReady && status.pendingEvents == 0 && !diagnosticWeb.otaBusy() &&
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
    if (previous == PowerState::Unknown && !change.changed) {
      // Повторний старт з тим самим станом не створює ще одне сповіщення.
      notify = !restartHistory.previousValid() ||
          (outbox.pending(0) == 0 && outbox.lastConfirmedState(0) != static_cast<uint8_t>(power.state()));
      event.type = power.state() == PowerState::Present ? EventType::StartupPresent : EventType::StartupAbsent;
      event.occurredAtMs = power.stableSince();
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
    event.bootId = restartHistory.bootId();
    uint8_t mask = 0;
    for (size_t recipient = 0; recipient < TelegramUsers::RECIPIENTS; ++recipient) {
      if (recipientEnabled(recipient)) mask |= static_cast<uint8_t>(1U << recipient);
      delivery[recipient].nextAttemptMs = 0;
      delivery[recipient].retryDelayMs = Config::TELEGRAM_RETRY_MIN_MS;
    }
    if (!outbox.append(event, mask, telegramInFlight ? activeThroughId : 0))
      Log.println("[Журнал] Переповнення або вичерпано номери подій; перевірте діагностику.");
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
  if (!powerTimeline.initialized() || power.pending() || diagnosticWeb.otaBusy() || now < nextHistoryAttemptMs) return;
  const auto timing = powerTimeline.checkpoint(wallClock);
  bool saved = false;
  if (historyDirty || outbox.dirty()) {
    PowerCheckpoint checkpoint;
    checkpoint.bootId = restartHistory.bootId();
    checkpoint.state = static_cast<uint32_t>(power.state());
    checkpoint.uptimeMs = now;
    checkpoint.adcMv = lastAdcMv;
    checkpoint.queuedEvents = static_cast<uint32_t>(pendingEvents());
    checkpoint.timing = timing;
    saved = outbox.commit(checkpoint, wallClock);
    if (saved) {
      restartHistory.acceptJournalCheckpoint(checkpoint);
      historyDirty = false;
      Log.printf("[Журнал] Стан і чергу збережено в NVS; очікують: %u.\n", static_cast<unsigned>(pendingEvents()));
    }
  } else {
    if (!HistoryConfig::checkpointDue(false, now, lastHistorySaveMs)) return;
    saved = restartHistory.save(static_cast<uint32_t>(power.state()), now, lastAdcMv,
                                static_cast<uint32_t>(pendingEvents()), timing);
  }
  if (saved) {
    lastHistorySaveMs = now;
    nextHistoryAttemptMs = 0;
  } else {
    nextHistoryAttemptMs = now + 5000;
    Log.println("[NVS] Запис не підтверджено; повтор через 5 с. Нові доставки очікують збереження.");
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
    if (result.recipient != activeRecipient || result.eventId != activeThroughId) {
      Log.println("[Telegram] Невідповідність завдання та результату; доставку зупинено.");
      telegramConfigured = false;
      return;
    }
    if (activeRecipient == 0) {
      lastTelegramHttp = result.httpCode;
      lastTelegramApi = result.apiCode;
      lastTelegramFailed = !result.success;
    }
    auto &schedule = delivery[activeRecipient];
    const uint64_t serverWaitMs = static_cast<uint64_t>(result.retryAfterSeconds) * 1000ULL;
    nextTelegramAttemptMs = now + (serverWaitMs > Config::TELEGRAM_SEND_INTERVAL_MS
                                      ? serverWaitMs : Config::TELEGRAM_SEND_INTERVAL_MS);
    if (result.success) {
      outbox.acknowledge(activeRecipient, result.eventId);
      schedule.reportedDrops = result.reportedDrops;
      schedule.retryDelayMs = Config::TELEGRAM_RETRY_MIN_MS;
      schedule.nextAttemptMs = nextTelegramAttemptMs;
      if (activeRecipient == 0) {
        lastSentEvent = result.eventId;
        snprintf(lastTelegramStatus, sizeof(lastTelegramStatus), "Доставку до події %" PRIu32 " підтверджено", result.eventId);
      }
      Log.printf("[Telegram] Доставку до події %" PRIu32 " підтверджено; адресат=%u.\n",
                 result.eventId, static_cast<unsigned>(activeRecipient + 1));
    } else {
      if (result.deliveryUncertain) {
        outbox.markUncertain(activeRecipient, result.eventId);
        if (activeRecipient == 0) ++unconfirmedEvents;
      }
      uint64_t waitMs = schedule.retryDelayMs;
      if (result.deliveryUncertain && waitMs < 30000) waitMs = 30000;
      if (serverWaitMs > waitMs) waitMs = serverWaitMs;
      schedule.nextAttemptMs = now + waitMs;
      const uint64_t doubled = static_cast<uint64_t>(schedule.retryDelayMs) * 2ULL;
      const uint32_t cap = Config::TELEGRAM_RETRY_MAX_MS < 60000 ? Config::TELEGRAM_RETRY_MAX_MS : 60000;
      schedule.retryDelayMs = doubled > cap ? cap : static_cast<uint32_t>(doubled);
      if (activeRecipient == 0)
        snprintf(lastTelegramStatus, sizeof(lastTelegramStatus), "%s; подія збережена для повтору",
                 result.deliveryUncertain ? "Підтвердження доставки втрачено" : sendErrorName(result.error));
      Log.printf("[Telegram] До події %" PRIu32 ": HTTP=%d; API=%d; збережено, повтор через %" PRIu64 " мс.\n",
                 result.eventId, result.httpCode, result.apiCode, waitMs);
    }
  }
  if (!telegramInFlight) refreshRecipients();
  // До кожної доставки стан, черга й попереднє підтвердження мають потрапити у flash.
  if (telegramInFlight || historyDirty || outbox.dirty() || !outbox.stored() || pendingEvents() == 0 ||
      !wifiConnected || !timeReady || now < nextTelegramAttemptMs || diagnosticWeb.otaBusy()) return;
  uint8_t selected = TelegramUsers::RECIPIENTS;
  for (uint8_t i = 0; i < TelegramUsers::RECIPIENTS; ++i) {
    const uint8_t candidate = (nextRecipient + i) % TelegramUsers::RECIPIENTS;
    if (recipientEnabled(candidate) && outbox.pending(candidate) && now >= delivery[candidate].nextAttemptMs) {
      selected = candidate;
      break;
    }
  }
  if (selected == TelegramUsers::RECIPIENTS) return;
  TelegramJob job;
  job.recipient = selected;
  snprintf(job.chat, sizeof(job.chat), "%s", recipients[selected].chat);
  job.count = outbox.batch(selected, job.events, job.possibleRepeat, TELEGRAM_BATCH_SIZE);
  job.queuedAtMs = now;
  job.droppedEvents = outbox.dropped();
  job.previouslyReportedDrops = delivery[selected].reportedDrops;
  job.clock = wallClock;
  if (job.count && xQueueSend(telegramJobs, &job, 0) == pdTRUE) {
    telegramInFlight = true;
    activeRecipient = selected;
    activeThroughId = job.events[job.count - 1].id;
    nextRecipient = (selected + 1) % TelegramUsers::RECIPIENTS;
    Log.printf("[Telegram] Надсилання %u подій до №%" PRIu32 "; адресат=%u.\n",
               static_cast<unsigned>(job.count), activeThroughId, static_cast<unsigned>(selected + 1));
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
                static_cast<unsigned>(Config::EVENT_QUEUE_CAPACITY * TelegramUsers::RECIPIENTS),
                outbox.dropped(), ESP.getFreeHeap(),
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
  status.droppedEvents = outbox.dropped();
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
  const auto users = telegramUsers.read();
  for (const auto &user : users.record.users) {
    if (user.id) ++status.configuredUsers;
    if (TelegramUsers::active(user)) ++status.enabledUsers;
  }
  status.userSubscribed = status.enabledUsers != 0;
  status.outboxAvailable = outbox.available();
  status.outboxDirty = outbox.dirty() || historyDirty;
  status.lastHttpCode = lastTelegramHttp;
  status.lastApiCode = lastTelegramApi;
  status.nextAttemptInMs = nextTelegramAttemptMs > now ? nextTelegramAttemptMs - now : 0;
  status.historyAvailable = restartHistory.available() || outbox.available();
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
      telegramInFlight ? "Надсилання…" : historyDirty || outbox.dirty() ? "Очікується запис журналу в NVS" : lastTelegramFailed ? lastTelegramStatus :
      pendingEvents() != 0 ? "Подія очікує надсилання" : lastTelegramStatus;
  snprintf(status.telegramStatus, sizeof(status.telegramStatus), "%s", telegramState);
  diagnosticSnapshot.update(status);
}

}  // Внутрішні компоненти прошивки.

void setup() {
  Serial.begin(115200);
  sessionId = esp_random();
  Log.setTime(millis());
  telegramUsers.begin(TelegramAccess::privateId(AccessConfig::ADMIN_USER_ID));
  backupWifiSettings.begin(Config::WIFI_BACKUP_SSID, Config::WIFI_BACKUP_PASSWORD);
  const auto backup = backupWifiSettings.read();
  activeBackupWifi = backup.record;
  backupWifiRevision = backup.revision;
  wifiFailover = WifiFailover(strlen(Config::WIFI_SSID) != 0, activeBackupWifi.enabled);
  restartHistory.begin();
  outbox.begin();
  if (outbox.stored()) restartHistory.restoreLatest(outbox.checkpoint());
  refreshRecipients();
  lastSentEvent = outbox.lastConfirmed(0);
  if (restartHistory.previousValid()) {
    powerTimeline.restore(restartHistory.previous().state, restartHistory.previous().timing);
  }
  // Не очікуємо підключення Serial Monitor: автономний запуск має працювати без USB-хоста.
  const esp_reset_reason_t resetReason = esp_reset_reason();
  Log.printf("\n[Запуск] Монітор домашнього електропостачання. Причина: %s (%d)\n",
                resetReasonName(resetReason), static_cast<int>(resetReason));
  Log.println("[Запуск] Стан і недоставлені події відновлюються з NVS; час синхронізується заново.");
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
                       recipientEnabled(0);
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
  servicePowerHistory(now);
  serviceWifi(now);
  serviceTelegram(now);
  printDiagnostics(now);
  updateDiagnosticSnapshot(now);
  diagnosticWeb.pollOta();
  // Передаємо процесор системним завданням; немає тривалих delay() чи циклів очікування.
  delay(1);
}
