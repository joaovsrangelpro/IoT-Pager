#pragma once

#include <stdint.h>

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
          uint8_t(mode == Mode::Called && pulse ? 48 : 0),
          uint8_t(mode == Mode::Waiting ? 48 : 0),
          uint8_t(mode == Mode::LedTest ? 48 : 0)};
}

void begin();
void set(Mode mode, uint32_t remainingMs = 0);

}  // namespace outputs
