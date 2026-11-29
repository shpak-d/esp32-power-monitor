#pragma once

#include "notification_text.h"

struct PowerEvent {
  uint32_t id = 0;
  uint32_t bootId = 0;
  NotificationText::EventType type = NotificationText::EventType::StartupPresent;
  uint64_t occurredAtMs = 0;
  uint64_t occurredUtcMs = 0;
  PowerTiming::Period previousPeriod;
  PowerTiming::Estimate storedEstimate;
  bool previousPeriodAvailable = false;
  bool detectedAfterRestart = false;
  bool restoredFromStorage = false;

  PowerTiming::Estimate estimate(const PowerTiming::Clock &clock) const {
    return restoredFromStorage ? storedEstimate : previousPeriod.estimate(clock);
  }
  bool utc(const PowerTiming::Clock &clock, uint64_t &value) const {
    if (occurredUtcMs != 0) { value = occurredUtcMs; return true; }
    return !restoredFromStorage && clock.toUtc(PowerTiming::Moment::relative(occurredAtMs), value);
  }
};
