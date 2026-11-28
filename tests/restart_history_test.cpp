#include <assert.h>
#include <stdio.h>
#include "../include/restart_history.h"

int main() {
  unsigned checks = 0;
  PreferencesStub::reset();
  LegacyPowerCheckpoint legacy;
  legacy.bootId = 7;
  legacy.state = 2;
  legacy.uptimeMs = 60000;
  legacy.adcMv = 1667;
  memcpy(PreferencesStub::data, &legacy, sizeof(legacy));
  PreferencesStub::length = sizeof(legacy);
  RestartHistory history;
  history.begin();
  assert(history.previousValid() && history.previous().bootId == 7 && history.bootId() == 8); ++checks;
  assert(history.previous().timing.lastObservedUtcMs == 0 && history.previous().timing.observedMinimumMs == 0); ++checks;
  assert(history.currentValid() && history.current().bootId == 7 && PreferencesStub::writes == 0); ++checks;

  PowerTiming::SavedTiming timing;
  timing.startEarliestUtcMs = 1000000;
  timing.startLatestUtcMs = 1002000;
  timing.lastObservedUtcMs = 1060000;
  timing.observedMinimumMs = 58000;
  assert(history.save(1, 120000, 0, 1, timing)); ++checks;
  assert(history.current().bootId == 8 && history.previous().bootId == 7 && history.bootId() == 8); ++checks;
  assert(history.current().timing.observedMinimumMs == 58000 && PreferencesStub::length == 64); ++checks;
  RestartHistory rebooted;
  rebooted.begin();
  assert(rebooted.bootId() == 9 && rebooted.previous().state == 1); ++checks;
  assert(rebooted.previous().timing.startLatestUtcMs == 1002000); ++checks;

  // Невдалий запис не замінює останній придатний контрольний запис у RAM.
  PreferencesStub::canWrite = false;
  assert(!rebooted.save(2, 200, 1667, 0, PowerTiming::SavedTiming())); ++checks;
  assert(rebooted.current().state == 1 && rebooted.current().bootId == 8); ++checks;
  RestartHistory afterFailure;
  afterFailure.begin();
  assert(afterFailure.previous().state == 1 && afterFailure.previous().timing.observedMinimumMs == 58000); ++checks;

  PreferencesStub::reset();
  legacy.magic = 0;
  memcpy(PreferencesStub::data, &legacy, sizeof(legacy));
  PreferencesStub::length = sizeof(legacy);
  RestartHistory invalid;
  invalid.begin();
  assert(!invalid.previousValid() && !invalid.currentValid() && invalid.bootId() == 1); ++checks;

  PreferencesStub::reset();
  PreferencesStub::canOpen = false;
  RestartHistory unavailable;
  unavailable.begin();
  assert(!unavailable.available() && !unavailable.save(1, 0, 0, 0, timing)); ++checks;
  printf("Restart history: %u checks passed.\n", checks);
  return 0;
}
