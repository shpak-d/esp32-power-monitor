#include <assert.h>
#include <stdio.h>
#include "../include/backup_wifi_settings.h"

using namespace BackupWifi;

int main() {
  PreferencesStub::reset();
  Storage fresh;
  fresh.begin("", "");
  assert(fresh.available() && !fresh.stored() && !fresh.current().enabled);
  assert(PreferencesStub::writes == 0);

  Record record;
  assert(prepare(fresh.current(), true, "Reserve network", "example-password", false, record) == Error::None);
  assert(fresh.save(record) == SaveResult::Saved && PreferencesStub::writes == 1);
  assert(fresh.save(record) == SaveResult::Unchanged && PreferencesStub::writes == 1);
  Storage rebooted;
  rebooted.begin("Firmware fallback", "fallback-password");
  assert(rebooted.stored() && strcmp(rebooted.current().ssid, "Reserve network") == 0);
  assert(strcmp(rebooted.current().password, "example-password") == 0);
  assert(PreferencesStub::writes == 1);

  Record next;
  assert(prepare(rebooted.current(), true, "Reserve network", nullptr, true, next) == Error::None);
  assert(strcmp(next.password, "example-password") == 0);
  assert(prepare(rebooted.current(), true, "New network", nullptr, true, next) == Error::NewNetworkPassword);
  assert(prepare(rebooted.current(), true, "New network", "", false, next) == Error::None);
  assert(next.enabled && next.password[0] == '\0');
  assert(prepare(record, true, "", "example-password", false, next) == Error::Ssid);
  assert(prepare(record, true, "123456789012345678901234567890123", "example-password", false, next) == Error::Ssid);
  assert(prepare(record, true, "bad\nname", "example-password", false, next) == Error::Ssid);
  assert(prepare(record, true, "Network", "short", false, next) == Error::Password);
  assert(passwordValid("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
  assert(!passwordValid("x123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));

  PreferencesStub::canWrite = false;
  assert(prepare(record, true, "Changed network", "changed-password", false, next) == Error::None);
  assert(rebooted.save(next) == SaveResult::Failed);
  assert(strcmp(rebooted.current().ssid, "Reserve network") == 0);
  Storage afterFailure;
  afterFailure.begin("", "");
  assert(strcmp(afterFailure.current().ssid, "Reserve network") == 0);

  PreferencesStub::canWrite = true;
  assert(prepare(record, false, nullptr, nullptr, true, next) == Error::None);
  assert(rebooted.save(next) == SaveResult::Saved);
  Storage disabled;
  disabled.begin("Firmware fallback", "fallback-password");
  assert(disabled.stored() && !disabled.current().enabled);
  assert(disabled.current().ssid[0] == '\0' && disabled.current().password[0] == '\0');
  const unsigned writes = PreferencesStub::writes;
  assert(disabled.save(next) == SaveResult::Unchanged && PreferencesStub::writes == writes);

  // Неповний або несумісний запис не відкриває випадкову мережу.
  PreferencesStub::record("backup-wifi", "settings").resize(sizeof(Record) - 1);
  Storage damaged;
  damaged.begin("", "");
  assert(!damaged.stored() && !damaged.current().enabled);
  Record broken = record;
  broken.version = 99;
  assert(fresh.save(broken) == SaveResult::Invalid);
  broken = record;
  memset(broken.ssid, 'x', sizeof(broken.ssid));
  assert(!valid(broken));

  PreferencesStub::reset();
  PreferencesStub::canOpen = false;
  Storage unavailable;
  unavailable.begin("Firmware fallback", "fallback-password");
  assert(!unavailable.available() && unavailable.current().enabled);
  assert(unavailable.save(record) == SaveResult::Unavailable);
  puts("Backup Wi-Fi: persistence, validation, failed writes and disable checks passed.");
}
