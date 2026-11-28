#pragma once

#include <stdint.h>

namespace PowerTiming {

enum class Precision : uint8_t { Unknown, Minimum, Exact, Range };

struct Moment {
  uint64_t value = 0;
  bool known = false;
  bool utc = false;
  Moment(uint64_t v = 0, bool k = false, bool u = false) : value(v), known(k), utc(u) {}

  static Moment relative(uint64_t value) { return {value, true, false}; }
  static Moment absolute(uint64_t value) { return {value, value != 0, true}; }
};

struct Boundary {
  Moment earliest;
  Moment latest;
  Boundary(Moment first = Moment(), Moment last = Moment()) : earliest(first), latest(last) {}
  static Boundary exact(uint64_t uptime) {
    return {Moment::relative(uptime), Moment::relative(uptime)};
  }
};

// Після кожного запуску потрібна нова синхронізація. Збережена дата не є годинником.
struct Clock {
  uint64_t epochMs = 0;
  uint64_t uptimeMs = 0;
  bool ready = false;
  Clock(uint64_t epoch = 0, uint64_t uptime = 0, bool valid = false)
      : epochMs(epoch), uptimeMs(uptime), ready(valid) {}

  bool toUtc(const Moment &moment, uint64_t &value) const {
    if (!moment.known) return false;
    if (moment.utc) { value = moment.value; return true; }
    if (!ready) return false;
    if (moment.value >= uptimeMs) {
      const uint64_t delta = moment.value - uptimeMs;
      if (UINT64_MAX - epochMs < delta) return false;
      value = epochMs + delta;
    } else {
      const uint64_t delta = uptimeMs - moment.value;
      if (epochMs < delta) return false;
      value = epochMs - delta;
    }
    return true;
  }

  bool difference(const Moment &end, const Moment &start, uint64_t &value) const {
    if (!end.known || !start.known) return false;
    uint64_t last = end.value;
    uint64_t first = start.value;
    if (end.utc != start.utc && (!toUtc(end, last) || !toUtc(start, first))) return false;
    if (last < first) return false;
    value = last - first;
    return true;
  }
};

struct Estimate {
  Precision precision = Precision::Unknown;
  uint64_t minimumMs = 0;
  uint64_t maximumMs = 0;
  Estimate(Precision p = Precision::Unknown, uint64_t minimum = 0, uint64_t maximum = 0)
      : precision(p), minimumMs(minimum), maximumMs(maximum) {}
};

struct Period {
  Boundary start;
  Boundary end;
  uint64_t observedMinimumMs = 0;
  bool crossesRestart = false;

  Estimate estimate(const Clock &clock) const {
    uint64_t minimum = 0;
    uint64_t maximum = 0;
    const bool haveMinimum = clock.difference(end.earliest, start.latest, minimum);
    const bool haveMaximum = clock.difference(end.latest, start.earliest, maximum);
    if (!haveMinimum || minimum < observedMinimumMs) minimum = observedMinimumMs;
    if (haveMaximum && maximum >= minimum) {
      const Precision precision = !crossesRestart && haveMinimum && minimum == maximum
                                      ? Precision::Exact : Precision::Range;
      return {precision, minimum, maximum};
    }
    // Зворотний/неузгоджений час не перетворюється на вигадану тривалість.
    return {minimum > 0 ? Precision::Minimum : Precision::Unknown, minimum, 0};
  }
};

struct SavedTiming {
  uint64_t startEarliestUtcMs = 0;
  uint64_t startLatestUtcMs = 0;
  uint64_t lastObservedUtcMs = 0;
  uint64_t observedMinimumMs = 0;
};

struct Change {
  Period previousPeriod;
  uint32_t previousState = 0;
  bool changed = false;
  bool afterRestart = false;
};

// Стани узгоджені з PowerState: 0 — невідомо, 1 — немає, 2 — є.
class Timeline {
 public:
  void restore(uint32_t state, const SavedTiming &timing) {
    savedState_ = state;
    saved_ = timing;
  }

  Change transition(uint32_t state, uint64_t firstSampleMs, uint64_t marginMs) {
    Change change;
    if (state_ == state || state == 0) return change;
    if (state_ == 0) {
      if (savedState_ != 0 && savedState_ != state) {
        Boundary uncertain;
        if (saved_.lastObservedUtcMs > marginMs) {
          uncertain.earliest = Moment::absolute(saved_.lastObservedUtcMs - marginMs);
        }
        uncertain.latest = Moment::relative(firstSampleMs + marginMs);
        change.previousState = savedState_;
        change.changed = true;
        change.afterRestart = true;
        change.previousPeriod.start = savedStart();
        change.previousPeriod.end = uncertain;
        change.previousPeriod.observedMinimumMs = saved_.observedMinimumMs;
        change.previousPeriod.crossesRestart = true;
        start_ = uncertain;
        crossesRestart_ = true;
      } else {
        // Однаковий стан до/після скидання не доводить безперервності між ними.
        // Можливий початок — від збереженої нижньої межі до першого відліку цього запуску.
        if (savedState_ == state) start_.earliest = savedStart().earliest;
        start_.latest = Moment::relative(firstSampleMs);
        crossesRestart_ = savedState_ != 0;
      }
    } else {
      change.previousState = state_;
      change.changed = true;
      change.previousPeriod = currentPeriod(firstSampleMs);
      start_ = Boundary::exact(firstSampleMs);
      crossesRestart_ = false;
    }
    state_ = state;
    observedFromMs_ = firstSampleMs;
    lastObservedMs_ = firstSampleMs;
    return change;
  }

  void observed(uint64_t now) { if (state_ != 0) lastObservedMs_ = now; }
  bool initialized() const { return state_ != 0; }

  Period currentPeriod(uint64_t now) const {
    Period period;
    if (!initialized()) return period;
    period.start = start_;
    period.end = Boundary::exact(now);
    period.observedMinimumMs = now >= observedFromMs_ ? now - observedFromMs_ : 0;
    period.crossesRestart = crossesRestart_;
    return period;
  }

  SavedTiming checkpoint(const Clock &clock) const {
    SavedTiming record;
    if (!initialized()) return record;
    clock.toUtc(start_.earliest, record.startEarliestUtcMs);
    clock.toUtc(start_.latest, record.startLatestUtcMs);
    if (record.startEarliestUtcMs != 0 && record.startLatestUtcMs != 0 &&
        record.startEarliestUtcMs > record.startLatestUtcMs) {
      record.startEarliestUtcMs = 0;
    }
    clock.toUtc(Moment::relative(lastObservedMs_), record.lastObservedUtcMs);
    record.observedMinimumMs = currentPeriod(lastObservedMs_).estimate(clock).minimumMs;
    return record;
  }

 private:
  Boundary savedStart() const {
    return {Moment::absolute(saved_.startEarliestUtcMs), Moment::absolute(saved_.startLatestUtcMs)};
  }

  uint32_t state_ = 0;
  uint32_t savedState_ = 0;
  SavedTiming saved_;
  Boundary start_;
  uint64_t observedFromMs_ = 0;
  uint64_t lastObservedMs_ = 0;
  bool crossesRestart_ = false;
};

}  // Часові межі та оцінки тривалості.
