#pragma once

#include <stdint.h>
#include <string.h>

namespace TelegramAccess {
enum class Role : uint8_t { None, User, Admin };

inline int64_t privateId(const char *text) {
  if (text == nullptr || *text == '\0') return 0;
  uint64_t value = 0;
  for (const char *p = text; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') return 0;
    const uint8_t digit = static_cast<uint8_t>(*p - '0');
    if (value > (9007199254740991ULL - digit) / 10) return 0;
    value = value * 10 + digit;
  }
  return static_cast<int64_t>(value);
}

// Перевіряємо відправника, тип чату й адресата. Ім'я/username не дають прав.
inline Role role(int64_t sender, int64_t chat, const char *chatType,
                 const char *admin, const char *user) {
  if (sender <= 0 || sender != chat || chatType == nullptr || strcmp(chatType, "private") != 0)
    return Role::None;
  if (sender == privateId(admin)) return Role::Admin;
  if (sender == privateId(user)) return Role::User;
  return Role::None;
}

enum class Command : uint8_t { Help, Status, Identity, Diagnostics, Denied };
inline Command command(Role role, const char *text) {
  if (role == Role::None) return Command::Denied;
  if (text == nullptr) return Command::Help;
  if (strcmp(text, "/status") == 0) return Command::Status;
  if (strcmp(text, "/whoami") == 0) return Command::Identity;
  if (strcmp(text, "/admin") == 0)
    return role == Role::Admin ? Command::Diagnostics : Command::Denied;
  return Command::Help;
}
}
