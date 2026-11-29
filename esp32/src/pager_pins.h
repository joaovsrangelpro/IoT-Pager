#pragma once

constexpr int kPinEpaperMosi = 11;
constexpr int kPinEpaperSck = 12;
constexpr int kPinEpaperCs = 10;
constexpr int kPinEpaperDc = 14;
constexpr int kPinEpaperRst = 15;
constexpr int kPinEpaperBusy = 16;
constexpr int kPinLoraRx = 47;
constexpr int kPinLoraTx = 48;
constexpr int kPinBotaoCentral = 5;
constexpr int kPinMotor = 4;
constexpr int kPinRgb = 38;

// O motor na placa física requer habilitação após confirmar a montagem.
#ifndef PAGER_MOTOR_ENABLED
#define PAGER_MOTOR_ENABLED 0
#endif
#ifndef PAGER_MOTOR_ACTIVE_HIGH
#define PAGER_MOTOR_ACTIVE_HIGH 1
#endif
#ifndef PAGER_LED_BRIGHTNESS
#define PAGER_LED_BRIGHTNESS 48
#endif
static_assert(PAGER_MOTOR_ENABLED == 0 || PAGER_MOTOR_ENABLED == 1);
static_assert(PAGER_MOTOR_ACTIVE_HIGH == 0 || PAGER_MOTOR_ACTIVE_HIGH == 1);
static_assert(PAGER_LED_BRIGHTNESS >= 0 && PAGER_LED_BRIGHTNESS <= 255);
constexpr bool kMotorEnabled = PAGER_MOTOR_ENABLED;
constexpr bool kMotorActiveHigh = PAGER_MOTOR_ACTIVE_HIGH;
constexpr unsigned kPagerLedBrightness = PAGER_LED_BRIGHTNESS;
constexpr int kPagerPins[] = {kPinEpaperMosi, kPinEpaperSck, kPinEpaperCs,
    kPinEpaperDc, kPinEpaperRst, kPinEpaperBusy, kPinLoraRx, kPinLoraTx,
    kPinBotaoCentral, kPinMotor, kPinRgb};
constexpr bool pagerPinsIndependent() {
  for (unsigned i = 0; i < sizeof(kPagerPins) / sizeof(kPagerPins[0]); ++i) {
    int pin = kPagerPins[i];
    if (pin < 0 || pin > 48 || pin == 0 || pin == 3 || pin == 19 || pin == 20 ||
        (pin >= 22 && pin <= 37) || pin == 45 || pin == 46) return false;
    for (unsigned j = 0; j < i; ++j) if (pin == kPagerPins[j]) return false;
  }
  return kPinRgb != 48;
}
static_assert(pagerPinsIndependent(), "Perfil GPIO: colisao ou pino de sistema.");
