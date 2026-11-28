#include <assert.h>
#include <stdio.h>
#include "../include/telegram_access.h"
#include "../include/wifi_failover.h"
#include "../include/history_config.h"

int main() {
  using namespace TelegramAccess;
  // Ідентифікатори вигадані; жодних персональних даних у тестах.
  assert(role(10001, 10001, "private", "10001", "20002") == Role::Admin);
  assert(role(20002, 20002, "private", "10001", "20002") == Role::User);
  assert(role(30003, 30003, "private", "10001", "20002") == Role::None);
  assert(role(10001, -10001, "group", "10001", "20002") == Role::None);
  assert(role(10001, 20002, "private", "10001", "20002") == Role::None);
  assert(role(0, 0, "private", "", "") == Role::None);
  assert(role(10001, 10001, "private", "10001", "10001") == Role::Admin);
  assert(command(Role::Admin, "/admin") == Command::Diagnostics);
  assert(command(Role::User, "/admin") == Command::Denied);
  assert(command(Role::None, "/status") == Command::Denied);
  assert(command(Role::User, "/status") == Command::Status);
  assert(command(Role::User, "/whoami") == Command::Identity);
  assert(command(Role::User, "/setadmin 20002") == Command::Help);
  assert(privateId("9007199254740991") == 9007199254740991LL);
  assert(privateId("9007199254740992") == 0);
  assert(privateId("10001x") == 0 && privateId("-10001") == 0);

  WifiFailover both(true, true);
  assert(both.first() == 0);
  assert(both.retry(0, false) == 1 && both.retry(1, false) == 0);
  assert(both.retry(1, true) == 0);  // Нова серія спроб починається з основної.
  WifiFailover primary(true, false), backup(false, true);
  assert(primary.retry(0, false) == 0);
  assert(backup.first() == 1 && backup.retry(1, false) == 1);

  assert(HistoryConfig::CHECKPOINT_INTERVAL_MS == 0);
  assert(!HistoryConfig::checkpointDue(false, 300000, 2000));
  assert(!HistoryConfig::checkpointDue(false, 8640000000ULL, 2000));
  assert(HistoryConfig::checkpointDue(true, 3000, 2000));
  assert(!HistoryConfig::checkpointDue(false, 3601999, 2000, 3600000));
  assert(HistoryConfig::checkpointDue(false, 3602000, 2000, 3600000));
  puts("Access, Wi-Fi failover and storage policy: all checks passed.");
}
