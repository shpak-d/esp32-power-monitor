#include <assert.h>
#include <stdio.h>
#include "../include/telegram_users.h"
#include "../include/power_outbox.h"

int main() {
  using namespace TelegramUsers;
  PreferencesStub::reset();
  Storage users;
  users.begin(10001);
  assert(users.available());
  for (const auto &user : users.read().users) assert(user.id == 0);
  assert(PreferencesStub::writes == 0);
  assert(users.update(Operation::Add, 10001) == Result::AdminLocked);
  assert(users.update(Operation::Remove, 10001) == Result::AdminLocked);
  assert(users.update(Operation::Enable, 10001, false) == Result::AdminLocked);
  assert(users.update(Operation::Add, 0) == Result::Invalid);
  assert(users.update(Operation::Add, -100) == Result::Invalid);
  assert(users.update(Operation::Add, 9007199254740992LL) == Result::Invalid);
  assert(users.update(Operation::Add, 20002) == Result::Saved);
  assert(users.update(Operation::Add, 20002) == Result::Duplicate);
  assert(!active(users.read().users[0])); // Поки не було /start — черги немає.
  assert(users.update(Operation::Start, 20002) == Result::Saved);
  assert(active(users.read().users[0]));
  const unsigned writes = PreferencesStub::writes;
  assert(users.update(Operation::Start, 20002) == Result::Unchanged && PreferencesStub::writes == writes);
  PowerOutbox<> pending;
  pending.begin();
  const uint32_t oldGeneration = users.read().users[0].generation;
  pending.bind(1, PowerOutbox<>::identity("20002", oldGeneration));
  PowerEvent powerLost;
  assert(pending.append(powerLost, 3));
  assert(users.update(Operation::Enable, 20002, false) == Result::Saved);
  assert(users.update(Operation::Start, 20002) == Result::NotFound); // /start не обходить вимикач.
  assert(users.update(Operation::Enable, 20002, true) == Result::Saved);
  assert(active(users.read().users[0]) && users.read().users[0].generation != oldGeneration);
  // loop міг ще не побачити проміжне «вимкнений», але старі повідомлення скасовуються.
  pending.bind(1, PowerOutbox<>::identity("20002", users.read().users[0].generation));
  assert(pending.pending(0) == 1 && pending.pending(1) == 0);
  assert(users.update(Operation::Enable, 20002, false) == Result::Saved);
  Storage rebooted;
  rebooted.begin(10001);
  assert(rebooted.read().users[0].id == 20002 && !active(rebooted.read().users[0]));
  assert(rebooted.update(Operation::Add, 30003) == Result::Saved);
  assert(rebooted.update(Operation::Remove, 20002) == Result::Saved);
  assert(rebooted.read().users[0].id == 0 && rebooted.read().users[1].id == 30003);
  assert(rebooted.update(Operation::Add, 40004, false) == Result::Saved);
  assert(rebooted.read().users[0].id == 40004 && !rebooted.read().users[0].started);
  assert(rebooted.update(Operation::Start, 40004) == Result::NotFound);
  PreferencesStub::canWrite = false;
  assert(rebooted.update(Operation::Enable, 40004) == Result::Failed);
  assert(!rebooted.read().users[0].enabled);
  Storage failed;
  failed.begin(10001);
  assert(!failed.read().users[0].enabled);
  PreferencesStub::canWrite = true;
  for (size_t i = 2; i < CAPACITY; ++i) assert(rebooted.update(Operation::Add, 50000 + i) == Result::Saved);
  assert(rebooted.update(Operation::Add, 60000) == Result::Full);
  assert(rebooted.update(Operation::Remove, 60000) == Result::NotFound);
  PreferencesStub::reset();
  PreferencesStub::canOpen = false;
  Storage unavailable;
  unavailable.begin(10001);
  assert(unavailable.update(Operation::Add, 20002) == Result::Unavailable);
  assert(unavailable.read().users[0].id == 0);
  puts("Telegram users: empty initial list, pinned owner, durable web switches, opt-in, stable slots, failures and capacity passed.");
}
