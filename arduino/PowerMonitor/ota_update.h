#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <esp_app_format.h>
#if __has_include(<esp_app_desc.h>)
#include <esp_app_desc.h>
#endif
#include <esp_http_server.h>
#include <mbedtls/base64.h>
#include "diagnostics.h"

#if __has_include("config.ota.h")
#include "config.ota.h"
#else
#include "config.ota.h.example"
#endif

// Завантаження виконує HTTP-завдання у неактивний OTA-розділ.
// Основний цикл лише перевіряє прапорець і виконує відкладений перезапуск.
class OtaUpdate {
 public:
  explicit OtaUpdate(DiagnosticLog &log) : log_(log) {}
  static constexpr uint32_t timeoutMs() { return 15UL * 60UL * 1000UL; }

  bool enabled() const {
    return strlen(OtaConfig::USERNAME) > 0 && strlen(OtaConfig::USERNAME) <= 32 &&
           strchr(OtaConfig::USERNAME, ':') == nullptr && strlen(OtaConfig::PASSWORD) >= 12 &&
           strlen(OtaConfig::PASSWORD) <= 96;
  }

  bool authenticated(httpd_req_t *request) { return enabled() && authenticate(request); }

  bool busy() {
    portENTER_CRITICAL(&mux_);
    const bool result = updating_ || restartPending_;
    portEXIT_CRITICAL(&mux_);
    return result;
  }

  void pollRestart() {
    portENTER_CRITICAL(&mux_);
    const bool restart = restartPending_ && static_cast<uint32_t>(millis() - restartRequestedMs_) >= 2500;
    portEXIT_CRITICAL(&mux_);
    if (restart) {
      log_.println("[OTA] Перезапуск для запуску нової прошивки.");
      ESP.restart();
    }
  }

  esp_err_t handle(httpd_req_t *request) {
    if (!enabled()) return reply(request, "503 Service Unavailable", false, "OTA вимкнено: задайте пароль у config.ota.h.");
    if (!authenticate(request)) return reply(request, "403 Forbidden", false, "Неправильний логін або пароль OTA.");
    if (busy()) return reply(request, "409 Conflict", false, "Оновлення або перезапуск уже виконується.");
    const size_t size = request->content_len;
    const size_t maximum = ESP.getFreeSketchSpace();
    if (maximum == 0) return reply(request, "409 Conflict", false, "Немає другого OTA-розділу. Спочатку прошийте через USB із розміткою, що підтримує OTA.");
    if (size < 288 || size > maximum) return reply(request, "400 Bad Request", false, "Неприпустимий розмір файла прошивки.");

    setUpdating(true);
    const uint32_t started = millis();
    uint8_t prefix[sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(uint32_t)];
    size_t prefixReceived = 0;
    while (prefixReceived < sizeof(prefix)) {
      const int received = receive(request, prefix + prefixReceived, sizeof(prefix) - prefixReceived, started);
      if (received <= 0) return fail(request, receiveErrorMessage(received));
      prefixReceived += static_cast<size_t>(received);
    }
    esp_image_header_t header;
    uint32_t appMagic = 0;
    memcpy(&header, prefix, sizeof(header));
    memcpy(&appMagic, prefix + sizeof(header) + sizeof(esp_image_segment_header_t), sizeof(appMagic));
    if (header.magic != ESP_IMAGE_HEADER_MAGIC || header.chip_id != ESP_CHIP_ID_ESP32C3 ||
        appMagic != ESP_APP_DESC_MAGIC_WORD) {
      return fail(request, "Потрібен файл програми для ESP32-C3: firmware.bin або .ino.bin. Bootloader, partitions і merged-файли не підходять.");
    }
    if (!Update.begin(size, U_FLASH)) return fail(request, "Не вдалося почати запис у неактивний OTA-розділ.");
    log_.printf("[OTA] Початок оновлення: %u байт. Пароль не записується в журнал.\n", static_cast<unsigned>(size));
    if (Update.write(prefix, sizeof(prefix)) != sizeof(prefix)) return fail(request, "Помилка запису початку прошивки.");

    size_t written = sizeof(prefix);
    uint8_t buffer[1024];
    unsigned loggedProgress = 0;
    while (written < size) {
      const size_t wanted = size - written < sizeof(buffer) ? size - written : sizeof(buffer);
      const int received = receive(request, buffer, wanted, started);
      if (received <= 0) {
        log_.printf("[OTA] Прийнято %u/%u байт за %" PRIu32 " мс.\n",
                    static_cast<unsigned>(written), static_cast<unsigned>(size),
                    static_cast<uint32_t>(millis() - started));
        return fail(request, receiveErrorMessage(received));
      }
      if (Update.write(buffer, static_cast<size_t>(received)) != static_cast<size_t>(received)) {
        return fail(request, "Помилка запису прошивки у flash.");
      }
      written += static_cast<size_t>(received);
      const unsigned progress = static_cast<unsigned>(written * 100ULL / size);
      if (progress >= loggedProgress + 10) {
        loggedProgress = progress;
        log_.printf("[OTA] Записано %u%%\n", progress);
      }
    }
    if (!Update.end()) return fail(request, "Перевірка або активація образу не вдалася. Поточна прошивка працює далі.");
    log_.println("[OTA] Прошивку перевірено й активовано; перезапуск через 2,5 с.");
    // Навіть якщо відповідь загубиться, успішно записаний образ має запуститися.
    portENTER_CRITICAL(&mux_);
    updating_ = false;
    restartPending_ = true;
    restartRequestedMs_ = millis();
    portEXIT_CRITICAL(&mux_);
    return reply(request, "200 OK", true, "Прошивку записано. ESP перезапуститься через 2,5 секунди; зачекайте відновлення Wi-Fi.");
  }

 private:
  bool authenticate(httpd_req_t *request) {
    char authorization[256];
    const size_t length = httpd_req_get_hdr_value_len(request, "Authorization");
    if (length < 7 || length >= sizeof(authorization) ||
        httpd_req_get_hdr_value_str(request, "Authorization", authorization, sizeof(authorization)) != ESP_OK ||
        strncmp(authorization, "Basic ", 6) != 0) return false;
    uint8_t decoded[160];
    size_t decodedLength = 0;
    if (mbedtls_base64_decode(decoded, sizeof(decoded), &decodedLength,
                             reinterpret_cast<const uint8_t *>(authorization + 6), length - 6) != 0) return false;
    char expected[160];
    const int expectedLength = snprintf(expected, sizeof(expected), "%s:%s", OtaConfig::USERNAME, OtaConfig::PASSWORD);
    if (expectedLength <= 0 || static_cast<size_t>(expectedLength) != decodedLength) return false;
    volatile uint8_t difference = 0;
    for (size_t i = 0; i < decodedLength; ++i) difference |= decoded[i] ^ static_cast<uint8_t>(expected[i]);
    return difference == 0;
  }

  static int receive(httpd_req_t *request, uint8_t *buffer, size_t size, uint32_t started) {
    const uint32_t waitingSince = millis();
    while (static_cast<uint32_t>(millis() - started) < timeoutMs()) {
      const int result = httpd_req_recv(request, reinterpret_cast<char *>(buffer), size);
      if (result == 0) return -10003;
      if (result != HTTPD_SOCK_ERR_TIMEOUT) return result;
      if (static_cast<uint32_t>(millis() - waitingSince) >= 30000) return -10002;
    }
    return -10001;
  }

  static const char *receiveErrorMessage(int result) {
    if (result == -10001) return "Вичерпано загальний ліміт OTA 15 хвилин. Поточна прошивка працює далі.";
    if (result == -10002) return "Нові дані OTA не надходили 30 секунд. Поточна прошивка працює далі.";
    if (result == -10003) return "Відправник закрив з'єднання OTA до завершення файла. Поточна прошивка працює далі.";
    return "Помилка мережевого з'єднання OTA. Поточна прошивка працює далі.";
  }

  void setUpdating(bool value) {
    portENTER_CRITICAL(&mux_);
    updating_ = value;
    portEXIT_CRITICAL(&mux_);
  }

  esp_err_t fail(httpd_req_t *request, const char *message) {
    const unsigned error = Update.getError();
    if (Update.isRunning()) Update.abort();
    setUpdating(false);
    log_.printf("[OTA] %s Код запису=%u\n", message, error);
    return reply(request, "400 Bad Request", false, message);
  }

  static esp_err_t reply(httpd_req_t *request, const char *status, bool ok, const char *message) {
    JsonDocument doc;
    doc["ok"] = ok;
    doc["message"] = message;
    String body;
    serializeJson(doc, body);
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "Connection", "close");
    const esp_err_t result = httpd_resp_send(request, body.c_str(), body.length());
    // При відмові не залишаємо непрочитаний файл у з'єднанні keep-alive.
    return ok ? result : ESP_FAIL;
  }

  DiagnosticLog &log_;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  bool updating_ = false;
  bool restartPending_ = false;
  uint32_t restartRequestedMs_ = 0;
};
