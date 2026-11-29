#include <Arduino.h>
#include <driver/gpio.h>

#include "pager_outputs.h"

#include "pager_pins.h"

namespace {

struct Command {
  outputs::Mode mode;
  uint32_t at;
  uint32_t duration;
};

portMUX_TYPE commandLock = portMUX_INITIALIZER_UNLOCKED;
Command command{};
TaskHandle_t task = nullptr;

void run(void *) {
  outputs::Mode previous = outputs::Mode::Off;
  uint32_t pulseAt = 0;
  bool motor = false;
  uint8_t red = 0;
  uint8_t green = 0;
  uint8_t blue = 0;
  for (;;) {
    portENTER_CRITICAL(&commandLock);
    Command current = command;
    portEXIT_CRITICAL(&commandLock);
    uint32_t now = millis();
    using outputs::Mode;
    Mode mode = now - current.at < current.duration ? current.mode : Mode::Off;
    if (previous != mode) {
      pulseAt = now;
      previous = mode;
    }
    auto next = outputs::levels(mode, now - pulseAt);
    if (kMotorEnabled && next.motor != motor) {
      digitalWrite(kPinMotor, next.motor == kMotorActiveHigh ? HIGH : LOW);
      motor = next.motor;
    }
    if (next.red != red || next.green != green || next.blue != blue) {
      rgbLedWrite(kPinRgb, next.red, next.green, next.blue);
      red = next.red;
      green = next.green;
      blue = next.blue;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

}  // namespace

namespace outputs {

void prepareMotor() {
  // Carrega o latch antes de habilitar a direção. O circuito externo
  // precisa manter o driver desligado enquanto o ESP ainda está em reset.
  gpio_set_level(gpio_num_t(kPinMotor), !kMotorActiveHigh);
  pinMode(kPinMotor, OUTPUT);
}

uint32_t stackFree() { return task ? uxTaskGetStackHighWaterMark(task) : 0; }

void begin() {
  rgbLedWrite(kPinRgb, 0, 0, 0);
  // O e-paper pode aguardar BUSY. As saídas têm prazo independente do display.
  if (xTaskCreate(run, "pager-outputs", 3072, nullptr, 2, &task) != pdPASS) {
    Serial.println("[Saidas] falha ao iniciar; motor e LED desativados.");
  }
}

void set(Mode mode, uint32_t remainingMs) {
  setAt(mode, remainingMs, millis());
}

void setAt(Mode mode, uint32_t remainingMs, uint32_t now) {
  portENTER_CRITICAL(&commandLock);
  command = {mode, now, remainingMs};
  portEXIT_CRITICAL(&commandLock);
}

}  // namespace outputs
