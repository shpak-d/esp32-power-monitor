#pragma once

#include <Preferences.h>
#include <stddef.h>
#include <string.h>
#include "power_event.h"
#include "restart_history.h"

// Стан і pending-маски адресатів змінюються одним NVS blob. Умовно успішна
// доставка не видаляє запис: лише явне підтвердження Telegram знімає pending-біт.
template <size_t Capacity = 32> class PowerOutbox {
 public:
  static constexpr size_t RECIPIENTS = 8;
  struct Entry {
    PowerEvent event;
    uint8_t pending = 0;
    uint8_t uncertain = 0;
  };
  static uint64_t identity(const char *chat, uint32_t generation = 0) {
    if (chat == nullptr || *chat == '\0') return 0;
    uint64_t hash = 14695981039346656037ULL;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(chat); *p; ++p)
      hash = (hash ^ *p) * 1099511628211ULL;
    if (generation) hash = (hash ^ generation) * 1099511628211ULL;
    return hash;
  }
  void begin() {
    available_ = preferences_.begin("power-outbox", false);
    if (!available_) return;
    const size_t length = preferences_.getBytesLength("journal");
    if (length < sizeof(Header) || length > sizeof(DiskRecord) ||
        preferences_.getBytes("journal", &disk_, length) != length || !valid(length)) return;
    header_ = disk_.header;
    for (size_t i = 0; i < header_.count; ++i) {
      const auto &stored = disk_.events[i];
      auto &entry = entries_[i];
      entry.event.id = stored.id;
      entry.event.bootId = stored.bootId;
      entry.event.type = static_cast<NotificationText::EventType>(stored.type);
      entry.event.occurredUtcMs = stored.utcMs;
      entry.event.storedEstimate = PowerTiming::Estimate(static_cast<PowerTiming::Precision>(stored.precision),
                                                        stored.minimumMs, stored.maximumMs);
      entry.event.previousPeriodAvailable = (stored.flags & 1) != 0;
      entry.event.detectedAfterRestart = (stored.flags & 2) != 0;
      entry.event.restoredFromStorage = true;
      entry.pending = stored.pending;
      entry.uncertain = stored.uncertain;
    }
    validStored_ = true;
  }
  bool stored() const { return validStored_; }
  bool available() const { return available_; }
  bool dirty() const { return dirty_; }
  const PowerCheckpoint &checkpoint() const { return header_.checkpoint; }
  uint32_t dropped() const { return header_.dropped; }
  uint32_t lastConfirmed(size_t recipient) const { return header_.lastConfirmed[recipient]; }
  uint8_t lastConfirmedState(size_t recipient) const { return header_.lastState[recipient]; }
  size_t count() const { return header_.count; }
  size_t pending(size_t recipient) const {
    if (recipient >= RECIPIENTS) return 0;
    size_t count = 0;
    for (size_t i = 0; i < header_.count; ++i) if (entries_[i].pending & (1U << recipient)) ++count;
    return count;
  }
  size_t pendingTotal() const {
    size_t count = 0;
    for (size_t recipient = 0; recipient < RECIPIENTS; ++recipient) count += pending(recipient);
    return count;
  }
  void bind(size_t recipient, uint64_t identity) {
    if (recipient >= RECIPIENTS || header_.identities[recipient] == identity) return;
    disable(recipient);
    header_.identities[recipient] = identity;
    header_.lastConfirmed[recipient] = 0;
    header_.lastState[recipient] = 0;
    dirty_ = true;
  }
  void disable(size_t recipient) {
    if (recipient >= RECIPIENTS) return;
    const uint8_t bit = static_cast<uint8_t>(1U << recipient);
    for (size_t i = 0; i < header_.count; ++i) {
      if (!(entries_[i].pending & bit)) continue;
      entries_[i].pending &= static_cast<uint8_t>(~bit);
      entries_[i].uncertain &= static_cast<uint8_t>(~bit);
      dirty_ = true;
    }
    compact();
  }
  bool append(PowerEvent &event, uint8_t recipients, uint32_t protectedThrough = 0) {
    if (header_.nextId == 0 || header_.nextId == UINT32_MAX) return false;
    event.id = header_.nextId++;
    dirty_ = true;
    if (!recipients) return true;
    if (header_.count == Capacity) {
      size_t remove = 0;
      while (remove < header_.count && entries_[remove].event.id <= protectedThrough) ++remove;
      if (remove == header_.count) { ++header_.dropped; return false; }
      erase(remove);
      ++header_.dropped;
    }
    entries_[header_.count].event = event;
    entries_[header_.count].pending = recipients;
    entries_[header_.count].uncertain = 0;
    ++header_.count;
    return true;
  }
  size_t batch(size_t recipient, PowerEvent *events, bool *possibleRepeat, size_t capacity) const {
    if (recipient >= RECIPIENTS) return 0;
    size_t count = 0;
    const uint8_t bit = static_cast<uint8_t>(1U << recipient);
    for (size_t i = 0; i < header_.count && count < capacity; ++i) {
      if (!(entries_[i].pending & bit)) continue;
      events[count] = entries_[i].event;
      possibleRepeat[count] = (entries_[i].uncertain & bit) || entries_[i].event.restoredFromStorage;
      ++count;
    }
    return count;
  }
  bool acknowledge(size_t recipient, uint32_t through) {
    if (recipient >= RECIPIENTS) return false;
    const uint8_t bit = static_cast<uint8_t>(1U << recipient);
    bool found = false;
    for (size_t i = 0; i < header_.count; ++i) {
      auto &entry = entries_[i];
      if (entry.event.id > through || !(entry.pending & bit)) continue;
      found = true;
      header_.lastConfirmed[recipient] = entry.event.id;
      header_.lastState[recipient] = entry.event.type == NotificationText::EventType::PowerLost ||
          entry.event.type == NotificationText::EventType::StartupAbsent ? 1 : 2;
      entry.pending &= static_cast<uint8_t>(~bit);
      entry.uncertain &= static_cast<uint8_t>(~bit);
      dirty_ = true;
    }
    compact();
    return found;
  }
  void markUncertain(size_t recipient, uint32_t through) {
    if (recipient >= RECIPIENTS) return;
    const uint8_t bit = static_cast<uint8_t>(1U << recipient);
    for (size_t i = 0; i < header_.count; ++i) {
      auto &entry = entries_[i];
      if (entry.event.id <= through && (entry.pending & bit) && !(entry.uncertain & bit)) {
        entry.uncertain |= bit;
        dirty_ = true;
      }
    }
  }
  bool commit(const PowerCheckpoint &checkpoint, const PowerTiming::Clock &clock) {
    header_.checkpoint = checkpoint;
    if (!available_) available_ = preferences_.begin("power-outbox", false);
    if (!available_ || checkpoint.state < 1 || checkpoint.state > 2) return false;
    disk_.header = header_;
    for (size_t i = 0; i < header_.count; ++i) {
      const auto &entry = entries_[i];
      StoredEvent stored;
      stored.id = entry.event.id;
      stored.bootId = entry.event.bootId;
      entry.event.utc(clock, stored.utcMs);
      const auto estimate = entry.event.estimate(clock);
      stored.minimumMs = estimate.minimumMs;
      stored.maximumMs = estimate.maximumMs;
      stored.precision = static_cast<uint8_t>(estimate.precision);
      stored.type = static_cast<uint8_t>(entry.event.type);
      stored.pending = entry.pending;
      stored.uncertain = entry.uncertain;
      stored.flags = (entry.event.previousPeriodAvailable ? 1 : 0) |
          ((entry.event.detectedAfterRestart || entry.event.previousPeriod.crossesRestart) ? 2 : 0);
      disk_.events[i] = stored;
    }
    const size_t bytes = sizeof(Header) + header_.count * sizeof(StoredEvent);
    if (preferences_.putBytes("journal", &disk_, bytes) != bytes) return false;
    dirty_ = false;
    validStored_ = true;
    return true;
  }
 private:
  struct Header {
    uint32_t magic = 0x504f4258;
    uint32_t version = 1;
    PowerCheckpoint checkpoint;
    uint64_t identities[RECIPIENTS]{};
    uint32_t lastConfirmed[RECIPIENTS]{};
    uint8_t lastState[RECIPIENTS]{};
    uint32_t nextId = 1;
    uint32_t count = 0;
    uint32_t dropped = 0;
    uint32_t reserved = 0;
  };
  struct StoredEvent {
    uint32_t id = 0;
    uint32_t bootId = 0;
    uint64_t utcMs = 0;
    uint64_t minimumMs = 0;
    uint64_t maximumMs = 0;
    uint8_t type = 0;
    uint8_t precision = 0;
    uint8_t flags = 0;
    uint8_t pending = 0;
    uint8_t uncertain = 0;
    uint8_t reserved[3]{};
  };
  static_assert(sizeof(Header) == 192, "Keep the NVS journal header compatible.");
  static_assert(sizeof(StoredEvent) == 40, "Keep persistent events compatible.");
  struct DiskRecord { Header header; StoredEvent events[Capacity]; };
  bool valid(size_t length) const {
    const auto &header = disk_.header;
    if (header.magic != 0x504f4258 || header.version != 1 || header.count > Capacity ||
        header.nextId == 0 || length != sizeof(Header) + header.count * sizeof(StoredEvent) ||
        header.checkpoint.magic != 0x504f5752 || header.checkpoint.version != 2 ||
        header.checkpoint.state < 1 || header.checkpoint.state > 2) return false;
    uint32_t previousId = 0;
    for (size_t recipient = 0; recipient < RECIPIENTS; ++recipient)
      if (header.lastState[recipient] > 2 || header.lastConfirmed[recipient] >= header.nextId) return false;
    for (size_t i = 0; i < header.count; ++i) {
      const auto &event = disk_.events[i];
      if (!event.pending || (event.uncertain & ~event.pending) || event.id <= previousId ||
          event.id >= header.nextId || event.type > static_cast<uint8_t>(NotificationText::EventType::StartupAbsent) ||
          event.precision > static_cast<uint8_t>(PowerTiming::Precision::Range) || event.flags > 3) return false;
      if ((event.precision == static_cast<uint8_t>(PowerTiming::Precision::Range) ||
           event.precision == static_cast<uint8_t>(PowerTiming::Precision::Exact)) && event.maximumMs < event.minimumMs)
        return false;
      previousId = event.id;
    }
    return true;
  }
  void erase(size_t index) {
    for (size_t i = index + 1; i < header_.count; ++i) entries_[i - 1] = entries_[i];
    --header_.count;
  }
  void compact() {
    for (size_t i = 0; i < header_.count;) {
      if (!entries_[i].pending) erase(i); else ++i;
    }
  }
  Preferences preferences_;
  Header header_;
  Entry entries_[Capacity]{};
  DiskRecord disk_;
  bool available_ = false;
  bool validStored_ = false;
  bool dirty_ = false;
};
