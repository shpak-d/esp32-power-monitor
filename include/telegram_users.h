#pragma once

#include <Preferences.h>
#include <stdint.h>
#include <string.h>

namespace TelegramUsers {
constexpr size_t CAPACITY = 7;  // Власник окремо + до 7 звичайних користувачів.
constexpr size_t RECIPIENTS = CAPACITY + 1;
struct User {
  int64_t id = 0;
  uint32_t enabled = 0;
  uint32_t started = 0;
  uint32_t generation = 0;
  uint32_t reserved = 0;
};
struct Record {
  uint32_t magic = 0x54475553;
  uint32_t version = 1;
  uint32_t nextGeneration = 1;
  uint32_t reserved = 0;
  User users[CAPACITY]{};
};
static_assert(sizeof(User) == 24 && sizeof(Record) == 184, "Keep the NVS registry layout compatible.");
enum class Operation : uint8_t { Add, Enable, Remove, Start };
enum class Result : uint8_t { Saved, Unchanged, Invalid, AdminLocked, Duplicate, Full, NotFound, Unavailable, Failed };
inline bool idValid(int64_t id) { return id > 0 && id <= 9007199254740991LL; }
inline bool active(const User &user) { return user.id != 0 && user.enabled && user.started; }

class Storage {
 public:
  void begin(int64_t adminId) {
    adminId_ = adminId;
    available_ = preferences_.begin("telegram-users", false);
    Record saved;
    if (available_ && preferences_.getBytesLength("registry") == sizeof(saved) &&
        preferences_.getBytes("registry", &saved, sizeof(saved)) == sizeof(saved) && valid(saved)) {
      record_ = saved;
      stored_ = true;
    }
  }
  const Record &read() const { return record_; }
  bool available() const { return available_; }
  Result update(Operation operation, int64_t id, bool enabled = true) {
    if (!idValid(id)) return Result::Invalid;
    if (id == adminId_) return Result::AdminLocked;
    Record next = record_;
    size_t found = CAPACITY, empty = CAPACITY;
    for (size_t i = 0; i < CAPACITY; ++i) {
      if (next.users[i].id == id) found = i;
      if (next.users[i].id == 0 && empty == CAPACITY) empty = i;
    }
    if (operation == Operation::Add) {
      if (found != CAPACITY) return Result::Duplicate;
      if (empty == CAPACITY) return Result::Full;
      if (next.nextGeneration == UINT32_MAX) return Result::Failed;
      next.users[empty].id = id;
      next.users[empty].enabled = enabled ? 1 : 0;
      next.users[empty].generation = next.nextGeneration++;
    } else {
      if (found == CAPACITY) return Result::NotFound;
      if (operation == Operation::Remove) next.users[found] = User();
      else if (operation == Operation::Enable) {
        if (!enabled && next.users[found].enabled) {
          if (next.nextGeneration == UINT32_MAX) return Result::Failed;
          // Навіть швидке «вимкнути → ввімкнути» під час POST має очистити стару чергу.
          next.users[found].generation = next.nextGeneration++;
        }
        next.users[found].enabled = enabled ? 1 : 0;
      }
      else if (operation == Operation::Start) {
        if (!next.users[found].enabled) return Result::NotFound;
        next.users[found].started = 1;
      } else return Result::Invalid;
    }
    if (stored_ && memcmp(&record_, &next, sizeof(next)) == 0) return Result::Unchanged;
    if (!available_) return Result::Unavailable;
    if (preferences_.putBytes("registry", &next, sizeof(next)) != sizeof(next)) return Result::Failed;
    record_ = next;
    stored_ = true;
    return Result::Saved;
  }
 private:
  bool valid(const Record &record) const {
    if (record.magic != 0x54475553 || record.version != 1 || !record.nextGeneration || record.reserved) return false;
    for (size_t i = 0; i < CAPACITY; ++i) {
      const auto &user = record.users[i];
      if (user.enabled > 1 || user.started > 1 || user.reserved) return false;
      if (user.id == 0) {
        if (user.enabled || user.started || user.generation) return false;
        continue;
      }
      if (!idValid(user.id) || user.id == adminId_ || !user.generation || user.generation >= record.nextGeneration) return false;
      for (size_t j = 0; j < i; ++j) if (record.users[j].id == user.id) return false;
    }
    return true;
  }
  Preferences preferences_;
  Record record_;
  int64_t adminId_ = 0;
  bool available_ = false;
  bool stored_ = false;
};
}
