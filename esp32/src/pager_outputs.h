#pragma once

#include <stdint.h>

#include "pager_pins.h"

namespace outputs {

enum class Mode { Off, Waiting, Called, MotorTest, LedTest };

struct Levels {
  bool motor;
  uint8_t red;
  uint8_t green;
  uint8_t blue;
};

inline Levels levels(Mode mode, uint32_t sinceModeMs) {
  bool pulse = (sinceModeMs / 500) % 2 == 0;
  return {mode == Mode::MotorTest || (mode == Mode::Called && pulse),
          uint8_t(mode == Mode::Called && pulse ? kPagerLedBrightness : 0),
          uint8_t(mode == Mode::Waiting ? kPagerLedBrightness : 0),
          uint8_t(mode == Mode::LedTest ? kPagerLedBrightness : 0)};
}

void prepareMotor();
void begin();
uint32_t stackFree();
void setAt(Mode mode, uint32_t remainingMs, uint32_t now);
void set(Mode mode, uint32_t remainingMs = 0);

}  // namespace outputs
