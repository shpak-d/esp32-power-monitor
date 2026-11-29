#pragma once

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <stdlib.h>
#include "diagnostics.h"
#include "diagnostics_page.h"
#include "ota_update.h"
#include "backup_wifi_runtime.h"
#include "telegram_users_runtime.h"
#include "telegram_access.h"

// HTTP працює у власному завданні ESP-IDF. Повільний телефон не затримує ADC.
class DiagnosticWeb {
 public:
  DiagnosticWeb(DiagnosticLog &log, DiagnosticSnapshot &snapshot, BackupWifiSettings &wifiSettings,
                TelegramUserSettings &users)
      : log_(log), snapshot_(snapshot), wifiSettings_(wifiSettings), users_(users), ota_(log) {}

  bool otaEnabled() const { return ota_.enabled(); }
  bool otaBusy() { return ota_.busy(); }
  void pollOta() { ota_.pollRestart(); }

  bool begin() {
    if (connectionChanges_ == nullptr) {
      connectionChanges_ = xQueueCreate(1, sizeof(bool));
      if (connectionChanges_ == nullptr) return false;
      if (xTaskCreate(controlTask, "web-control", 6144, this, 1, nullptr) != pdPASS) {
        vQueueDelete(connectionChanges_);
        connectionChanges_ = nullptr;
        return false;
      }
    }
    const bool connected = true;
    return xQueueOverwrite(connectionChanges_, &connected) == pdTRUE;
  }

  void disconnected() {
    if (connectionChanges_ != nullptr) {
      const bool connected = false;
      xQueueOverwrite(connectionChanges_, &connected);
    }
  }

  bool ready() {
    portENTER_CRITICAL(&stateMux_);
    const bool result = ready_;
    portEXIT_CRITICAL(&stateMux_);
    return result;
  }

  bool mdnsReady() {
    portENTER_CRITICAL(&stateMux_);
    const bool result = mdnsReady_;
    portEXIT_CRITICAL(&stateMux_);
    return result;
  }

 private:
  void setReady(bool value) {
    portENTER_CRITICAL(&stateMux_);
    ready_ = value;
    portEXIT_CRITICAL(&stateMux_);
  }

  bool startMdns() {
    MDNS.end();
    const bool started = MDNS.begin("esp-light");
    if (started) {
      MDNS.addService("http", "tcp", 80);
      MDNS.addServiceTxt("http", "tcp", "path", "/");
      log_.println("[Журнал] mDNS запущено: http://esp-light.local/. Адреса за IP також доступна.");
    } else {
      log_.printf("[Журнал] mDNS не запущено; повтор через 5 с. Відкривайте http://%s/; вільна RAM=%u.\n",
                   WiFi.localIP().toString().c_str(), ESP.getFreeHeap());
    }
    portENTER_CRITICAL(&stateMux_);
    mdnsReady_ = started;
    portEXIT_CRITICAL(&stateMux_);
    return started;
  }

  static void controlTask(void *context) {
    static_cast<DiagnosticWeb *>(context)->controlLoop();
  }

  void controlLoop() {
    bool connected = false;
    bool retry = false;
    bool retryMdns = false;
    for (;;) {
      const BaseType_t received = xQueueReceive(connectionChanges_, &connected,
                                                (retry || retryMdns) ? pdMS_TO_TICKS(5000) : portMAX_DELAY);
      if (received != pdTRUE && !retry) {
        // Повтор mDNS не зупиняє справний HTTP-сервер.
        if (retryMdns && connected && WiFi.status() == WL_CONNECTED) retryMdns = !startMdns();
        continue;
      }
      retry = false;
      retryMdns = false;
      // Закриваємо з'єднання старої мережі поза основним циклом вимірювання.
      // Навіть якщо проміжна подія втрати Wi-Fi вже замінена новою, сервер перезапускається.
      setReady(false);
      portENTER_CRITICAL(&stateMux_);
      mdnsReady_ = false;
      portEXIT_CRITICAL(&stateMux_);
      MDNS.end();
      if (server_ != nullptr) {
        httpd_stop(server_);
        server_ = nullptr;
      }
      if (!connected || WiFi.status() != WL_CONNECTED) {
        log_.println("[Журнал] Сервер зупинено після втрати Wi-Fi; журнал у RAM збережено.");
        continue;
      }
      if (!startServer()) {
        log_.println("[Журнал] Не вдалося запустити HTTP-сервер; повтор через 5 с. ADC і Telegram працюють далі.");
        retry = true;
        continue;
      }
      setReady(true);
      log_.printf("[Журнал] Сервер готовий: http://%s/\n", WiFi.localIP().toString().c_str());
      retryMdns = !startMdns();
    }
  }

  bool startServer() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.task_priority = 1;
    config.stack_size = 8192;
    config.max_open_sockets = 3;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    config.max_uri_handlers = 10;
    const esp_err_t started = httpd_start(&server_, &config);
    if (started != ESP_OK) {
      log_.printf("[Журнал] HTTP: %s; вільна RAM=%u.\n", esp_err_to_name(started), ESP.getFreeHeap());
      return false;
    }
    const char *paths[] = {"/", "/api/status", "/api/logs", "/logs.txt", "/api/update", "/history.json", "/api/wifi", "/api/wifi", "/api/telegram/users", "/api/telegram/users"};
    esp_err_t (*handlers[])(httpd_req_t *) = {pageHandler, statusHandler, logsHandler, downloadHandler, updateHandler, historyHandler, wifiReadHandler, wifiSaveHandler, usersReadHandler, usersSaveHandler};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
      httpd_uri_t uri{};
      uri.uri = paths[i];
      uri.method = (i == 4 || i == 7 || i == 9) ? HTTP_POST : HTTP_GET;
      uri.handler = handlers[i];
      uri.user_ctx = this;
      if (httpd_register_uri_handler(server_, &uri) != ESP_OK) {
        httpd_stop(server_);
        server_ = nullptr;
        return false;
      }
    }
    return true;
  }

  static DiagnosticWeb &self(httpd_req_t *request) {
    return *static_cast<DiagnosticWeb *>(request->user_ctx);
  }

  static void headers(httpd_req_t *request, const char *type) {
    httpd_resp_set_type(request, type);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
  }

  static esp_err_t pageHandler(httpd_req_t *request) {
    headers(request, "text/html; charset=utf-8");
    return httpd_resp_send(request, DIAGNOSTICS_PAGE, sizeof(DIAGNOSTICS_PAGE) - 1);
  }

  static esp_err_t statusHandler(httpd_req_t *request) {
    const DiagnosticStatus status = self(request).snapshot_.read();
    JsonDocument doc;
    doc["session"] = status.sessionId;
    doc["boot"] = status.bootId;
    doc["uptime_ms"] = status.uptimeMs;
    doc["power"] = status.power;
    doc["pending"] = status.pending;
    doc["power_known"] = status.powerKnown;
    doc["adc_mv"] = status.adcMv;
    doc["adc_raw"] = status.adcRaw;
    doc["off_mv"] = status.offThresholdMv;
    doc["on_mv"] = status.onThresholdMv;
    doc["debounce_ms"] = status.debounceMs;
    doc["reset"] = status.resetReason;
    doc["wifi"] = status.wifiConnected;
    doc["rssi"] = status.rssi;
    doc["ip"] = status.ip;
    doc["firmware"] = status.firmwareVersion;
    doc["web_ready"] = status.webReady;
    doc["mdns_ready"] = status.mdnsReady;
    doc["wifi_network"] = status.wifiNetwork == 0 ? "primary" : "backup";
    doc["backup_wifi_configured"] = status.backupWifiConfigured;
    doc["backup_wifi_stored"] = status.backupWifiStored;
    doc["time_ready"] = status.timeReady;
    doc["telegram"] = status.telegramStatus;
    doc["telegram_configured"] = status.telegramConfigured;
    doc["telegram_in_flight"] = status.telegramInFlight;
    doc["http"] = status.lastHttpCode;
    doc["api"] = status.lastApiCode;
    doc["last_sent_event"] = status.lastSentEvent;
    doc["unconfirmed_events"] = status.unconfirmedEvents;
    doc["user_subscribed"] = status.userSubscribed;
    doc["configured_users"] = status.configuredUsers;
    doc["enabled_users"] = status.enabledUsers;
    doc["outbox_available"] = status.outboxAvailable;
    doc["outbox_dirty"] = status.outboxDirty;
    doc["next_attempt_ms"] = status.nextAttemptInMs;
    doc["queued"] = status.pendingEvents;
    doc["dropped"] = status.droppedEvents;
    doc["free_heap"] = status.freeHeap;
    doc["history_available"] = status.historyAvailable;
    doc["previous_valid"] = status.previousValid;
    doc["previous_boot"] = status.previousBoot;
    doc["previous_power"] = status.previousPower;
    doc["previous_adc_mv"] = status.previousAdcMv;
    doc["previous_uptime_ms"] = status.previousUptimeMs;
    doc["previous_queued"] = status.previousPendingEvents;
    doc["current_period"] = status.currentPeriod;
    doc["last_period"] = status.lastPeriod;
    doc["history_interval_ms"] = status.historyIntervalMs;
    doc["history_age_ms"] = status.historyAgeMs;
    doc["history_clock_ready"] = status.historyClockReady;
    doc["history_saved_this_boot"] = status.historySavedThisBoot;
    doc["ota_enabled"] = self(request).otaEnabled();
    doc["ota_busy"] = self(request).otaBusy();
    doc["ota_max_bytes"] = ESP.getFreeSketchSpace();
    doc["ota_timeout_ms"] = OtaUpdate::timeoutMs();
    String body;
    serializeJson(doc, body);
    headers(request, "application/json; charset=utf-8");
    return httpd_resp_send(request, body.c_str(), body.length());
  }

  static esp_err_t updateHandler(httpd_req_t *request) {
    return self(request).ota_.handle(request);
  }

  static esp_err_t wifiReply(httpd_req_t *request, const char *status, bool ok, const char *message) {
    JsonDocument doc;
    doc["ok"] = ok;
    doc["message"] = message;
    String body;
    serializeJson(doc, body);
    headers(request, "application/json; charset=utf-8");
    httpd_resp_set_status(request, status);
    return httpd_resp_send(request, body.c_str(), body.length());
  }

  static bool wifiAuthorized(httpd_req_t *request) {
    auto &web = self(request);
    if (!web.otaEnabled()) {
      wifiReply(request, "503 Service Unavailable", false, "Налаштування вимкнені: задайте пароль адміністратора в config.ota.h.");
      return false;
    }
    if (!web.ota_.authenticated(request)) {
      wifiReply(request, "403 Forbidden", false, "Неправильний логін або пароль адміністратора.");
      return false;
    }
    return true;
  }

  static esp_err_t wifiReadHandler(httpd_req_t *request) {
    if (!wifiAuthorized(request)) return ESP_OK;
    const auto settings = self(request).wifiSettings_.read();
    JsonDocument doc;
    doc["ok"] = true;
    doc["enabled"] = settings.record.enabled != 0;
    doc["ssid"] = settings.record.ssid;
    doc["password_set"] = settings.record.password[0] != '\0';
    doc["source"] = settings.stored ? "saved" : "firmware";
    doc["storage_available"] = settings.available;
    String body;
    serializeJson(doc, body);
    headers(request, "application/json; charset=utf-8");
    return httpd_resp_send(request, body.c_str(), body.length());
  }

  static esp_err_t wifiSaveHandler(httpd_req_t *request) {
    if (!wifiAuthorized(request)) return ESP_OK;
    auto &web = self(request);
    if (web.otaBusy()) return wifiReply(request, "409 Conflict", false, "Дочекайтеся завершення оновлення прошивки.");
    if (request->content_len == 0 || request->content_len > 512)
      return wifiReply(request, "400 Bad Request", false, "Некоректний розмір налаштувань.");
    char body[513];
    size_t received = 0;
    while (received < request->content_len) {
      const int bytes = httpd_req_recv(request, body + received, request->content_len - received);
      if (bytes <= 0) return wifiReply(request, "400 Bad Request", false, "Налаштування не отримані повністю.");
      received += static_cast<size_t>(bytes);
    }
    body[received] = '\0';
    JsonDocument doc;
    if (deserializeJson(doc, body, received, DeserializationOption::NestingLimit(3)) || !doc["enabled"].is<bool>())
      return wifiReply(request, "400 Bad Request", false, "Некоректні дані налаштувань.");
    const bool enabled = doc["enabled"].as<bool>();
    const bool keepPassword = doc["password"].isNull();
    if (enabled && (!doc["ssid"].is<const char *>() ||
        doc["ssid"].as<JsonString>().size() != strlen(doc["ssid"].as<const char *>()) ||
        (!keepPassword && (!doc["password"].is<const char *>() ||
         doc["password"].as<JsonString>().size() != strlen(doc["password"].as<const char *>())))))
      return wifiReply(request, "400 Bad Request", false, "SSID і пароль мають бути текстовими рядками.");
    const auto current = web.wifiSettings_.read();
    BackupWifi::Record next;
    const auto error = BackupWifi::prepare(current.record, enabled, doc["ssid"] | "",
                                            doc["password"] | "", keepPassword, next);
    if (error == BackupWifi::Error::Ssid)
      return wifiReply(request, "400 Bad Request", false, "Назва мережі має містити від 1 до 32 байтів без керівних символів.");
    if (error == BackupWifi::Error::Password)
      return wifiReply(request, "400 Bad Request", false, "Пароль має містити 8–63 байти або 64 шістнадцяткові символи. Для відкритої мережі виберіть відповідну позначку.");
    if (error == BackupWifi::Error::NewNetworkPassword)
      return wifiReply(request, "400 Bad Request", false, "Для нової мережі введіть пароль або позначте «Мережа без пароля».");
    const auto saved = web.wifiSettings_.save(next);
    if (saved == BackupWifi::SaveResult::Unavailable || saved == BackupWifi::SaveResult::Failed)
      return wifiReply(request, "503 Service Unavailable", false, "Не вдалося зберегти у NVS. Попередні налаштування залишилися чинними.");
    if (saved == BackupWifi::SaveResult::Invalid)
      return wifiReply(request, "400 Bad Request", false, "Некоректні налаштування резервної мережі.");
    if (saved == BackupWifi::SaveResult::Saved)
      web.log_.println("[Wi-Fi] Налаштування резервної мережі збережено у NVS. Пароль не виводиться.");
    return wifiReply(request, "200 OK", true, next.enabled
        ? "Резервну мережу збережено. Вона використовуватиметься при наступному підключенні; поточне з'єднання не розривається."
        : "Резервну мережу вимкнено, її збережені реквізити очищено.");
  }

  static esp_err_t usersReply(httpd_req_t *request, const char *message = "") {
    auto &web = self(request);
    const auto settings = web.users_.read();
    JsonDocument doc;
    doc["ok"] = true;
    doc["message"] = message;
    doc["storage_available"] = settings.available;
    doc["capacity"] = TelegramUsers::CAPACITY;
    char id[24];
    snprintf(id, sizeof(id), "%" PRId64, web.users_.adminId());
    doc["admin_id"] = id;
    JsonArray users = doc["users"].to<JsonArray>();
    for (const auto &user : settings.record.users) {
      if (!user.id) continue;
      auto row = users.add<JsonObject>();
      snprintf(id, sizeof(id), "%" PRId64, user.id);
      row["id"] = id;
      row["enabled"] = user.enabled != 0;
      row["started"] = user.started != 0;
    }
    String body;
    serializeJson(doc, body);
    headers(request, "application/json; charset=utf-8");
    return httpd_resp_send(request, body.c_str(), body.length());
  }

  static esp_err_t usersReadHandler(httpd_req_t *request) {
    if (!wifiAuthorized(request)) return ESP_OK;
    return usersReply(request);
  }

  static esp_err_t usersSaveHandler(httpd_req_t *request) {
    if (!wifiAuthorized(request)) return ESP_OK;
    auto &web = self(request);
    if (web.otaBusy()) return wifiReply(request, "409 Conflict", false, "Дочекайтеся завершення OTA.");
    if (!request->content_len || request->content_len > 256)
      return wifiReply(request, "400 Bad Request", false, "Некоректний розмір запиту.");
    char body[257];
    size_t received = 0;
    while (received < request->content_len) {
      const int bytes = httpd_req_recv(request, body + received, request->content_len - received);
      if (bytes <= 0) return wifiReply(request, "400 Bad Request", false, "Запит отримано не повністю.");
      received += static_cast<size_t>(bytes);
    }
    body[received] = '\0';
    JsonDocument doc;
    if (deserializeJson(doc, body, received, DeserializationOption::NestingLimit(2)) ||
        !doc["id"].is<const char *>() || !doc["action"].is<const char *>() ||
        doc["id"].as<JsonString>().size() != strlen(doc["id"].as<const char *>()) ||
        doc["action"].as<JsonString>().size() != strlen(doc["action"].as<const char *>()))
      return wifiReply(request, "400 Bad Request", false, "ID має бути рядком із цифрами.");
    const int64_t id = TelegramAccess::privateId(doc["id"]);
    const char *action = doc["action"];
    TelegramUsers::Operation operation;
    if (strcmp(action, "add") == 0) operation = TelegramUsers::Operation::Add;
    else if (strcmp(action, "set") == 0) operation = TelegramUsers::Operation::Enable;
    else if (strcmp(action, "remove") == 0) operation = TelegramUsers::Operation::Remove;
    else return wifiReply(request, "400 Bad Request", false, "Невідома дія.");
    if (operation != TelegramUsers::Operation::Remove && !doc["enabled"].is<bool>())
      return wifiReply(request, "400 Bad Request", false, "Вкажіть стан користувача.");
    const auto result = web.users_.update(operation, id, doc["enabled"] | false);
    using TelegramUsers::Result;
    switch (result) {
      case Result::Saved:
      case Result::Unchanged:
        web.log_.println("[Telegram] Список користувачів оновлено через вебінтерфейс.");
        return usersReply(request, operation == TelegramUsers::Operation::Remove ? "Користувача видалено; його черга очищується."
            : operation == TelegramUsers::Operation::Enable && !doc["enabled"].as<bool>()
              ? "Користувача вимкнено; його черга очищується." : "Збережено. Для першої активації користувач має надіслати /start боту.");
      case Result::AdminLocked: return wifiReply(request, "403 Forbidden", false, "Адміністратор закріплений; його не можна змінити.");
      case Result::Duplicate: return wifiReply(request, "409 Conflict", false, "Цей ID уже доданий.");
      case Result::Full: return wifiReply(request, "409 Conflict", false, "Доступно до 7 звичайних користувачів.");
      case Result::NotFound: return wifiReply(request, "404 Not Found", false, "Користувача не знайдено.");
      case Result::Invalid: return wifiReply(request, "400 Bad Request", false, "Введіть додатний Telegram ID із цифр.");
      default: return wifiReply(request, "503 Service Unavailable", false, "Не вдалося записати у NVS. Зміни не застосовані.");
    }
  }

  static esp_err_t historyHandler(httpd_req_t *request) {
    const DiagnosticStatus status = self(request).snapshot_.read();
    JsonDocument doc;
    doc["storage"] = "NVS";
    doc["version"] = 2;
    doc["checkpoint_interval_ms"] = status.historyIntervalMs;
    doc["last_save_age_ms"] = status.historyAgeMs;
    doc["saved_this_boot"] = status.historySavedThisBoot;
    doc["clock_ready"] = status.historyClockReady;
    doc["current_state"] = status.power;
    doc["current_period"] = status.currentPeriod;
    doc["last_completed_period"] = status.lastPeriod;
    doc["stored"]["valid"] = status.storedTimingValid;
    doc["stored"]["boot"] = status.storedBoot;
    doc["stored"]["state"] = status.storedPower;
    doc["stored"]["uptime_ms"] = status.storedUptimeMs;
    doc["stored"]["start_earliest_utc_ms"] = status.storedStartEarliestUtcMs;
    doc["stored"]["start_latest_utc_ms"] = status.storedStartLatestUtcMs;
    doc["stored"]["last_observed_utc_ms"] = status.storedObservedUtcMs;
    doc["stored"]["observed_minimum_ms"] = status.storedMinimumMs;
    doc["note"] = "Після перезапуску тривалість може бути діапазоном або нижньою межею. Час, коли ESP не працювала, не вимірюється її лічильником.";
    String body;
    serializeJson(doc, body);
    headers(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Content-Disposition", "attachment; filename=esp-power-history.json");
    return httpd_resp_send(request, body.c_str(), body.length());
  }

  static esp_err_t logsHandler(httpd_req_t *request) {
    uint64_t after = 0;
    const size_t queryLength = httpd_req_get_url_query_len(request);
    if (queryLength > 0) {
      char query[64];
      char value[24];
      if (queryLength >= sizeof(query) ||
          httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Завеликий запит");
      }
      if (httpd_query_key_value(query, "after", value, sizeof(value)) == ESP_OK) {
        if (value[0] == '\0' || strlen(value) > 20) {
          return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Некоректний номер запису");
        }
        for (const char *p = value; *p != '\0'; ++p) {
          if (*p < '0' || *p > '9') {
            return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Некоректний номер запису");
          }
        }
        after = strtoull(value, nullptr, 10);
      }
    }

    DiagnosticLog &log = self(request).log_;
    const uint64_t last = log.latest();
    uint64_t first = last >= DiagnosticLog::CAPACITY ? last - DiagnosticLog::CAPACITY + 1 : 1;
    // Перший екран отримує короткий хвіст. Повний журнал є в /logs.txt.
    if (after == 0 && last > 32 && first < last - 31) first = last - 31;
    char chunk[1024];
    snprintf(chunk, sizeof(chunk), "{\"first\":%" PRIu64 ",\"last\":%" PRIu64 ",\"entries\":[", first, last);
    headers(request, "application/json; charset=utf-8");
    if (httpd_resp_send_chunk(request, chunk, strlen(chunk)) != ESP_OK) return ESP_FAIL;
    bool comma = false;
    String batch;
    batch.reserve(2048);
    const uint64_t start = after >= last ? last + 1 : (after < first ? first : after + 1);
    for (uint64_t sequence = start; sequence <= last; ++sequence) {
      DiagnosticLog::Entry entry;
      if (!log.read(sequence, entry)) continue;
      JsonDocument doc;
      doc["seq"] = entry.sequence;
      doc["ms"] = entry.uptimeMs;
      doc["text"] = entry.text;
      String encoded;
      serializeJson(doc, encoded);
      if (batch.length() + encoded.length() + 1 > 2048 && batch.length() != 0) {
        if (httpd_resp_send_chunk(request, batch.c_str(), batch.length()) != ESP_OK) return ESP_FAIL;
        batch = "";
      }
      if (comma) batch += ',';
      batch += encoded;
      comma = true;
    }
    if (batch.length() != 0 && httpd_resp_send_chunk(request, batch.c_str(), batch.length()) != ESP_OK) return ESP_FAIL;
    if (httpd_resp_send_chunk(request, "]}", 2) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(request, nullptr, 0);
  }

  static esp_err_t downloadHandler(httpd_req_t *request) {
    DiagnosticWeb &web = self(request);
    const DiagnosticStatus status = web.snapshot_.read();
    char chunk[2560];
    snprintf(chunk, sizeof(chunk),
             "Монітор електропостачання ESP32-C3\nЗапуск №%" PRIu32 "; час роботи=%" PRIu64 " мс\n"
             "Причина запуску: %s\nСтан: %s; ADC=%" PRIu32 " мВ; пороги=%" PRIu32 "/%" PRIu32 " мВ\n"
             "Telegram: %s; HTTP=%" PRId32 "; API=%" PRId32 "; черга=%" PRIu32 "; втрачено=%" PRIu32 "\n"
             "Попередній запис: %s; запуск №%" PRIu32 "; стан=%s; ADC=%" PRIu32 " мВ; час=%" PRIu64 " мс\n"
             "Поточний період: %s\nПопередній завершений період: %s\nЗапис історії кожні %" PRIu32 " мс; UTC=%s\n\n",
             status.bootId, status.uptimeMs, status.resetReason, status.power, status.adcMv,
             status.offThresholdMv, status.onThresholdMv, status.telegramStatus, status.lastHttpCode,
             status.lastApiCode, status.pendingEvents, status.droppedEvents,
             status.previousValid ? "є" : "немає", status.previousBoot, status.previousPower,
             status.previousAdcMv, status.previousUptimeMs, status.currentPeriod, status.lastPeriod,
             status.historyIntervalMs, status.historyClockReady ? "синхронізовано" : "очікується");
    headers(request, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(request, "Content-Disposition", "attachment; filename=esp-light-log.txt");
    if (httpd_resp_send_chunk(request, chunk, strlen(chunk)) != ESP_OK) return ESP_FAIL;
    const uint64_t last = web.log_.latest();
    const uint64_t first = last >= DiagnosticLog::CAPACITY ? last - DiagnosticLog::CAPACITY + 1 : 1;
    for (uint64_t sequence = first; sequence <= last; ++sequence) {
      DiagnosticLog::Entry entry;
      if (!web.log_.read(sequence, entry)) continue;
      snprintf(chunk, sizeof(chunk), "[%" PRIu64 " мс] %s\n", entry.uptimeMs, entry.text);
      if (httpd_resp_send_chunk(request, chunk, strlen(chunk)) != ESP_OK) return ESP_FAIL;
    }
    return httpd_resp_send_chunk(request, nullptr, 0);
  }

  DiagnosticLog &log_;
  DiagnosticSnapshot &snapshot_;
  BackupWifiSettings &wifiSettings_;
  TelegramUserSettings &users_;
  httpd_handle_t server_ = nullptr;
  QueueHandle_t connectionChanges_ = nullptr;
  portMUX_TYPE stateMux_ = portMUX_INITIALIZER_UNLOCKED;
  bool ready_ = false;
  bool mdnsReady_ = false;
  OtaUpdate ota_;
};
