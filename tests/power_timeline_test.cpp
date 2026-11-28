#include <assert.h>
#include <stdio.h>
#include "../include/power_timeline.h"

using namespace PowerTiming;

int main() {
  unsigned checks = 0;
  const Clock noClock;

  // Перший відомий стан міг початися до запуску ESP: є лише нижня межа.
  Timeline first;
  assert(!first.transition(2, 100, 2000).changed); ++checks;
  Estimate estimate = first.currentPeriod(5100).estimate(noClock);
  assert(estimate.precision == Precision::Minimum && estimate.minimumMs == 5000); ++checks;
  Change off = first.transition(1, 10100, 2000);
  assert(off.changed && off.previousState == 2 && !off.afterRestart); ++checks;
  assert(off.previousPeriod.estimate(noClock).precision == Precision::Minimum); ++checks;
  Change on = first.transition(2, 20100, 2000);
  estimate = on.previousPeriod.estimate(noClock);
  assert(estimate.precision == Precision::Exact && estimate.minimumMs == 10000); ++checks;

  SavedTiming saved;
  saved.startEarliestUtcMs = 1000000;
  saved.startLatestUtcMs = 1000000;
  saved.lastObservedUtcMs = 1060000;
  saved.observedMinimumMs = 60000;
  Timeline restarted;
  restarted.restore(2, saved);
  Change lostAfterReset = restarted.transition(1, 100, 2000);
  assert(lostAfterReset.changed && lostAfterReset.afterRestart && lostAfterReset.previousState == 2); ++checks;
  estimate = lostAfterReset.previousPeriod.estimate(noClock);
  assert(estimate.precision == Precision::Minimum && estimate.minimumMs == 60000); ++checks;
  const Clock synchronized(1070000, 10000, true);
  estimate = lostAfterReset.previousPeriod.estimate(synchronized);
  assert(estimate.precision == Precision::Range && estimate.minimumMs == 60000 && estimate.maximumMs == 62100); ++checks;

  // Відкладена синхронізація не змінює збережений момент самої події.
  const Clock laterSync(1080000, 20000, true);
  assert(lostAfterReset.previousPeriod.estimate(laterSync).maximumMs == 62100); ++checks;
  restarted.observed(10000);
  SavedTiming second = restarted.checkpoint(synchronized);
  assert(second.lastObservedUtcMs == 1070000 && second.startEarliestUtcMs == 1058000 &&
         second.startLatestUtcMs == 1062100 && second.observedMinimumMs == 9900); ++checks;

  // Наступне відновлення після ще одного скидання використовує UTC-межі.
  Timeline twice;
  twice.restore(1, second);
  Change restoredAfterReset = twice.transition(2, 0, 2000);
  estimate = restoredAfterReset.previousPeriod.estimate(Clock(1075000, 0, true));
  assert(estimate.precision == Precision::Range && estimate.minimumMs == 9900 && estimate.maximumMs == 19000); ++checks;

  // Однаковий стан з обох боків перезапуску не є доказом безперервності.
  Timeline same;
  same.restore(2, saved);
  assert(!same.transition(2, 100, 2000).changed); ++checks;
  Change afterSame = same.transition(1, 10000, 2000);
  estimate = afterSame.previousPeriod.estimate(Clock(1200000, 0, true));
  assert(estimate.precision == Precision::Range && estimate.minimumMs == 9900 && estimate.maximumMs == 210000); ++checks;

  // Відсутність NTP і старі записи без UTC не породжують вигаданого часу.
  Timeline withoutNtp;
  SavedTiming countersOnly;
  countersOnly.observedMinimumMs = 123400;
  withoutNtp.restore(1, countersOnly);
  Change unknownRestore = withoutNtp.transition(2, 20, 2000);
  estimate = unknownRestore.previousPeriod.estimate(noClock);
  assert(estimate.precision == Precision::Minimum && estimate.minimumMs == 123400); ++checks;
  Timeline legacy;
  legacy.restore(1, SavedTiming());
  assert(legacy.transition(2, 0, 2000).previousPeriod.estimate(noClock).precision == Precision::Unknown); ++checks;

  // Зворотний стрибок календарного часу не дає величезного unsigned-інтервалу.
  estimate = lostAfterReset.previousPeriod.estimate(Clock(900000, 0, true));
  assert(estimate.precision == Precision::Minimum && estimate.minimumMs == 60000); ++checks;
  uint64_t value = 0;
  assert(!Clock(10, 1000, true).toUtc(Moment::relative(0), value)); ++checks;
  assert(!Clock(UINT64_MAX - 1, 0, true).toUtc(Moment::relative(10), value)); ++checks;

  // Тривалості довші за період 32-бітного millis() не обрізаються.
  Timeline longRun;
  longRun.transition(2, 0, 2000);
  longRun.transition(1, 8640000000ULL, 2000);
  estimate = longRun.transition(2, 12960000000ULL, 2000).previousPeriod.estimate(noClock);
  assert(estimate.precision == Precision::Exact && estimate.minimumMs == 4320000000ULL); ++checks;
  assert(!longRun.transition(2, 12960000001ULL, 2000).changed); ++checks;

  // Довге повне знеструмлення розширює інтервал, а не зникає з підрахунку.
  estimate = lostAfterReset.previousPeriod.estimate(Clock(2060000, 0, true));
  assert(estimate.precision == Precision::Range && estimate.minimumMs == 60000 && estimate.maximumMs == 1062100); ++checks;
  Timeline clockMovedBack;
  clockMovedBack.restore(2, saved);
  clockMovedBack.transition(2, 100, 2000);
  clockMovedBack.observed(1000);
  const SavedTiming safeRecord = clockMovedBack.checkpoint(Clock(900000, 0, true));
  assert(safeRecord.startEarliestUtcMs == 0 && safeRecord.startLatestUtcMs == 900100); ++checks;

  printf("Power timeline: %u checks passed.\n", checks);
  return 0;
}
