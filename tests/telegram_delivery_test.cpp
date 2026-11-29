#include <assert.h>
#include <stdio.h>
#include "../include/telegram_delivery.h"

int main() {
  // Telegram уже створив повідомлення, але заголовок/тіло відповіді не дійшло:
  // ці результати позначаються як можливий повтор, але подія лишається у NVS.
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

  puts("Telegram delivery: uncertain acknowledgements and explicit API responses classified.");
}
