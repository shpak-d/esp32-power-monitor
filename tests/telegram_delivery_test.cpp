#include <assert.h>
#include <stdio.h>
#include "../include/telegram_delivery.h"
#include "../include/telegram_subscription.h"

int main() {
  // Telegram уже створив повідомлення, але заголовок/тіло відповіді не дійшло:
  // ці результати не повинні спричинити повторний POST і другу копію.
  assert(TelegramDelivery::uncertainSend(-11, false));
  assert(TelegramDelivery::uncertainSend(-5, false));
  assert(TelegramDelivery::uncertainSend(200, false));
  assert(TelegramDelivery::uncertainSend(502, false));
  // До з'єднання/повного передавання повідомлення ще можна безпечно повторювати.
  assert(!TelegramDelivery::uncertainSend(-1, false));
  assert(!TelegramDelivery::uncertainSend(-2, false));
  assert(!TelegramDelivery::uncertainSend(-3, false));
  assert(!TelegramDelivery::uncertainSend(429, true));
  assert(!TelegramDelivery::uncertainSend(200, true));
  assert(!TelegramDelivery::uncertainSend(400, true));

  PreferencesStub::reset();
  TelegramSubscription waiting;
  waiting.begin(10001);
  assert(!waiting.active() && PreferencesStub::writes == 0);
  assert(waiting.setActive(true) && waiting.active());
  assert(PreferencesStub::writes == 1);
  assert(waiting.setActive(true) && PreferencesStub::writes == 1);
  TelegramSubscription rebooted;
  rebooted.begin(10001);
  assert(rebooted.active());
  TelegramSubscription differentUser;
  differentUser.begin(20002);
  assert(!differentUser.active());
  assert(rebooted.setActive(false) && !rebooted.active());
  TelegramSubscription blocked;
  blocked.begin(10001);
  assert(!blocked.active());
  PreferencesStub::canWrite = false;
  assert(!blocked.setActive(true) && blocked.active());
  TelegramSubscription failedPersistence;
  failedPersistence.begin(10001);
  assert(!failedPersistence.active());
  TelegramSubscription noUser;
  noUser.begin(0);
  assert(!noUser.setActive(true) && !noUser.active());
  puts("Telegram delivery: ambiguous acknowledgements, safe retries and opt-in persistence passed.");
}
