#pragma once

#include "pager_protocol.h"

namespace pager {

constexpr uint32_t kSyncWindowMs = 45000;
#ifndef PAGER_STALE_MINUTES
#define PAGER_STALE_MINUTES 35
#endif
static_assert(PAGER_STALE_MINUTES >= 5 && PAGER_STALE_MINUTES <= 1440);
constexpr uint32_t kQueueStaleMs = PAGER_STALE_MINUTES * 60000UL;

enum class Screen { Connecting, Available, Waiting, Called, Cancelled, Stale, Unavailable };

// Prazo absoluto de millis(), com comparações válidas durante rollover.
constexpr bool deadlineReached(uint32_t now, uint32_t deadline) {
  return uint32_t(now - deadline) < 0x80000000UL;
}

class Session {
 public:
  void challenge(uint32_t nonce, uint32_t now);
  void disconnect();
  void tick(uint32_t now);
  void invalidate() { linkLost_ = true; }
  bool accept(const Snapshot &message, uint32_t now, uint32_t trustedEpoch = 0);
  Screen screen(uint32_t now) const;
  uint32_t clock(uint32_t now) const;
  const Snapshot &latest() const { return latest_; }
  bool synchronized() const { return synchronized_; }
  uint32_t alertRemaining(uint32_t now) const;

 private:
  Snapshot latest_ = {};
  bool synchronized_ = false;
  bool linkLost_ = false;
  uint32_t nonce_ = 0;
  uint32_t sentAt_ = 0;
  uint32_t receivedAt_ = 0;
  uint32_t cancelledAt_ = 0;
  uint32_t clockAt_ = 0;
  uint32_t anchorEpoch_ = 0;
  uint32_t uncertainty_ = 0;
  uint64_t alertedEntry_ = 0;
  uint32_t alertStartedAt_ = 0;
  uint32_t alertDuration_ = 0;
};

}  // namespace pager
