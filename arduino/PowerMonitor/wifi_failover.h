#pragma once

#include <stdint.h>

// Без сканування й очікування в loop(): кожній мережі дається один інтервал спроби.
class WifiFailover {
 public:
  WifiFailover(bool primary, bool backup) : primary_(primary), backup_(backup) {}
  uint8_t first() const { return primary_ ? 0 : 1; }
  uint8_t retry(uint8_t current, bool wasConnected) const {
    if (wasConnected) return first();
    if (primary_ && backup_) return current == 0 ? 1 : 0;
    return first();
  }
 private:
  bool primary_;
  bool backup_;
};
