#include <assert.h>
#include <stdio.h>
#include "../include/power_outbox.h"

using NotificationText::EventType;
using PowerTiming::Clock;
using PowerTiming::Precision;

PowerCheckpoint checkpoint(uint32_t boot, uint32_t state, uint64_t uptime) {
  PowerCheckpoint record;
  record.bootId = boot;
  record.state = state;
  record.uptimeMs = uptime;
  return record;
}
PowerEvent event(EventType type, uint32_t boot, uint64_t now) {
  PowerEvent value;
  value.type = type;
  value.bootId = boot;
  value.occurredAtMs = now;
  value.previousPeriodAvailable = true;
  value.previousPeriod.start = PowerTiming::Boundary::exact(now - 20000);
  value.previousPeriod.end = PowerTiming::Boundary::exact(now);
  return value;
}

int main() {
  PreferencesStub::reset();
  const Clock clock(1700000000000ULL, 100000, true);
  PowerOutbox<> first;
  first.begin();
  first.bind(0, PowerOutbox<>::identity("10001"));
  first.bind(1, PowerOutbox<>::identity("20002"));
  assert(!first.stored() && first.dirty());
  auto start = event(EventType::StartupPresent, 1, 100000);
  assert(first.append(start, 3) && start.id == 1);
  assert(first.commit(checkpoint(1, 2, 102000), clock));
  assert(first.acknowledge(0, 1) && first.acknowledge(1, 1));
  assert(first.commit(checkpoint(1, 2, 103000), clock));
  assert(first.count() == 0 && first.lastConfirmedState(0) == 2);

  // Reset на вимкненні: попередній стан відновлюється, нова подія записана
  // до будь-якого POST. Reset до надсилання не стирає втрату живлення.
  PowerOutbox<> loss;
  loss.begin();
  assert(loss.checkpoint().state == 2 && loss.lastConfirmed(0) == 1);
  PowerTiming::Timeline timeline;
  timeline.restore(loss.checkpoint().state, loss.checkpoint().timing);
  const auto change = timeline.transition(1, 200, 2000);
  assert(change.changed && change.afterRestart && change.previousState == 2);
  auto lost = event(EventType::PowerLost, 2, 22000);
  assert(loss.append(lost, 3) && lost.id == 2);
  assert(loss.commit(checkpoint(2, 1, 24000), clock));
  PowerOutbox<> beforeSend;
  beforeSend.begin();
  assert(beforeSend.pending(0) == 1 && beforeSend.checkpoint().state == 1);

  // Другий reset на поверненні живлення. Відновлення й попередня недоставлена
  // втрата залишаються в порядку та можуть піти одним повідомленням.
  auto restored = event(EventType::PowerRestored, 3, 24000);
  assert(beforeSend.append(restored, 3) && restored.id == 3);
  assert(beforeSend.commit(checkpoint(3, 2, 26000), clock));
  PowerEvent batch[4]; bool repeated[4]{};
  assert(beforeSend.batch(0, batch, repeated, 4) == 2);
  assert(batch[0].id == 2 && batch[1].id == 3);
  assert(batch[0].type == EventType::PowerLost && batch[1].type == EventType::PowerRestored);

  // Втрачений HTTP acknowledgement залишає обидві події, номери й оцінки.
  beforeSend.markUncertain(0, 3);
  assert(beforeSend.commit(checkpoint(3, 2, 30000), clock));
  PowerOutbox<> retry;
  retry.begin();
  assert(retry.batch(0, batch, repeated, 4) == 2 && repeated[0] && repeated[1]);
  assert(batch[1].estimate(Clock()).precision == Precision::Exact);
  assert(batch[1].estimate(Clock()).minimumMs == 20000);
  uint64_t utc = 0;
  assert(batch[1].utc(Clock(), utc) && utc == 1699999924000ULL);

  // Успіх знімає лише маску відповідного адресата; ACK теж переживає reset.
  assert(retry.acknowledge(0, 3));
  assert(retry.pending(0) == 0 && retry.pending(1) == 2);
  assert(retry.commit(checkpoint(3, 2, 31000), clock));
  PowerOutbox<> confirmed;
  confirmed.begin();
  assert(confirmed.pending(0) == 0 && confirmed.lastConfirmed(0) == 3);
  assert(confirmed.lastConfirmedState(0) == 2);
  PowerTiming::Timeline sameState;
  sameState.restore(confirmed.checkpoint().state, confirmed.checkpoint().timing);
  assert(!sameState.transition(2, 200, 2000).changed);

  // Вимкнення очищує чергу. Інший ID у тому самому слоті не одержує старе.
  confirmed.disable(1);
  assert(confirmed.count() == 0 && confirmed.pendingTotal() == 0);
  assert(confirmed.commit(checkpoint(4, 2, 2000), Clock()));
  auto next = event(EventType::PowerLost, 4, 22000);
  assert(confirmed.append(next, 3) && next.id == 4);
  confirmed.bind(1, PowerOutbox<>::identity("30003"));
  assert(confirmed.pending(0) == 1 && confirmed.pending(1) == 0);

  // Невдалий атомарний запис залишає старі стан і чергу узгодженими.
  PreferencesStub::canWrite = false;
  assert(!confirmed.commit(checkpoint(4, 1, 24000), Clock()));
  assert(confirmed.dirty());
  PowerOutbox<> failedWrite;
  failedWrite.begin();
  assert(failedWrite.checkpoint().state == 2 && failedWrite.count() == 0);
  PreferencesStub::canWrite = true;
  assert(confirmed.commit(checkpoint(4, 1, 25000), Clock()));
  confirmed.acknowledge(0, 4);
  PreferencesStub::canWrite = false;
  assert(!confirmed.commit(checkpoint(4, 1, 26000), Clock()));
  PowerOutbox<> failedAck;
  failedAck.begin();
  assert(failedAck.batch(0, batch, repeated, 4) == 1 && batch[0].id == 4 && repeated[0]);
  // Без NTP старий millis не переводиться у дату нового запуску.
  assert(!batch[0].utc(clock, utc));

  // Компактна точка новіша за журнал лише у межах того самого/новішого boot.
  PreferencesStub::canWrite = true;
  RestartHistory compact;
  compact.begin();
  compact.restoreLatest(checkpoint(4, 1, 25000));
  assert(compact.bootId() == 5);
  assert(compact.save(1, 300000, 0, 1, PowerTiming::SavedTiming()));
  assert(PreferencesStub::record("power-history", "checkpoint").size() == 64);
  RestartHistory latest;
  latest.begin();
  latest.restoreLatest(checkpoint(4, 1, 25000));
  assert(latest.previous().bootId == 5 && latest.previous().uptimeMs == 300000);
  latest.restoreLatest(checkpoint(6, 2, 1000));
  assert(latest.bootId() == 7 && latest.previous().state == 2);

  // Переповнення не зачіпає пакет, який уже передали мережевому завданню.
  PreferencesStub::reset();
  PowerOutbox<3> small;
  small.begin();
  auto e1 = event(EventType::PowerLost, 1, 20000);
  auto e2 = event(EventType::PowerRestored, 1, 40000);
  auto e3 = event(EventType::PowerLost, 1, 60000);
  auto e4 = event(EventType::PowerRestored, 1, 80000);
  assert(small.append(e1, 1) && small.append(e2, 1) && small.append(e3, 1));
  assert(small.append(e4, 1, 2) && small.dropped() == 1);
  assert(small.batch(0, batch, repeated, 4) == 3);
  assert(batch[0].id == 1 && batch[1].id == 2 && batch[2].id == 4);
  assert(!small.append(e3, 1, 4) && small.dropped() == 2);
  assert(small.commit(checkpoint(1, 2, 82000), clock));
  auto &raw = PreferencesStub::record("power-outbox", "journal");
  raw.resize(raw.size() - 1);
  PowerOutbox<3> truncated;
  truncated.begin();
  assert(!truncated.stored() && truncated.count() == 0);
  puts("Power outbox: resets at both edges, atomic state/queue, uncertain delivery, ACK, user removal, overflow and time recovery passed.");
}
