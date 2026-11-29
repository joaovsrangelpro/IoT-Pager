#include "pager_session.h"

namespace pager {

void Session::challenge(uint32_t nonce, uint32_t now) {
  nonce_ = nonce;
  sentAt_ = now;
  synchronized_ = false;
}

void Session::disconnect() {
  nonce_ = 0;
  synchronized_ = false;
  linkLost_ = true;
}

void Session::tick(uint32_t now) {
  if (latest_.serverEpoch && now - receivedAt_ >= kQueueStaleMs) linkLost_ = true;
  if (now - alertStartedAt_ >= alertDuration_) alertDuration_ = 0;
}

uint32_t Session::clock(uint32_t now) const {
  return anchorEpoch_ ? anchorEpoch_ + (now - clockAt_) / 1000 : 0;
}

bool Session::accept(const Snapshot &message, uint32_t now, uint32_t trustedEpoch) {
  if (!nonce_ || message.nonce != nonce_ || message.serverEpoch <= latest_.serverEpoch) return false;
  uint32_t priorClock = clock(now);
  uint32_t travel = now - sentAt_;
  if (!synchronized_ && travel > kSyncWindowMs) return false;
  if (trustedEpoch && (uint64_t(message.serverEpoch) + 45 < trustedEpoch ||
                       uint64_t(trustedEpoch) + 5 < message.serverEpoch)) return false;
  if (synchronized_ && priorClock && (uint64_t(message.serverEpoch) + 45 < priorClock ||
                     uint64_t(priorClock) + 45 < message.serverEpoch)) return false;

  if (!synchronized_) {
    anchorEpoch_ = message.serverEpoch;
    clockAt_ = now;
    // A idade real da resposta é limitada pelo tempo de ida e volta, mais
    // a resolução de segundos do servidor. O relógio da placa pode derivar.
    uncertainty_ = travel / 1000 + 2;
    synchronized_ = true;
  }

  if (message.status == QueueStatus::Served) {
    uint64_t upper = uint64_t(clock(now)) + uncertainty_ + (now - clockAt_) / 600000;
    if (trustedEpoch && uint64_t(trustedEpoch) + 1 > upper) upper = uint64_t(trustedEpoch) + 1;
    if (uint64_t(message.serverEpoch) + 1 > upper) upper = uint64_t(message.serverEpoch) + 1;
    uint64_t age = upper - message.serverEpoch + message.servedAge;
    uint32_t remaining = age < message.callTimeout ? (message.callTimeout - age) * 1000 : 0;
    if (alertedEntry_ == message.entryId && remaining > alertRemaining(now)) {
      remaining = alertRemaining(now);
    }
    alertedEntry_ = message.entryId;
    alertDuration_ = remaining;
    alertStartedAt_ = now;
  } else if (latest_.status == QueueStatus::Served) {
    alertDuration_ = 0;
  }
  if (message.status == QueueStatus::Cancelled &&
      (latest_.status != QueueStatus::Cancelled || latest_.entryId != message.entryId)) {
    cancelledAt_ = now;
  }
  latest_ = message;
  linkLost_ = false;
  receivedAt_ = now;
  return true;
}

uint32_t Session::alertRemaining(uint32_t now) const {
  uint32_t elapsed = now - alertStartedAt_;
  return elapsed >= alertDuration_ ? 0 : alertDuration_ - elapsed;
}

Screen Session::screen(uint32_t now) const {
  if (!latest_.serverEpoch) return Screen::Connecting;
  if (linkLost_ || now - receivedAt_ >= kQueueStaleMs) return Screen::Stale;
  switch (latest_.status) {
    case QueueStatus::Waiting: return Screen::Waiting;
    case QueueStatus::Served: return alertRemaining(now) ? Screen::Called : Screen::Available;
    case QueueStatus::Cancelled:
      return now - cancelledAt_ < 12000 ? Screen::Cancelled : Screen::Available;
    case QueueStatus::Available: return Screen::Available;
    case QueueStatus::Unavailable: return Screen::Unavailable;
  }
  return Screen::Stale;
}

}  // namespace pager
