// Driver nao bloqueante do modem LoRaWAN Radioenge (comandos AT pela UART),
// conforme o material de ENG4051 (Projeto 07): Serial1 a 9600 baud,
// RX do ESP32 no GPIO47 e TX no GPIO48.
#pragma once

#include <Arduino.h>

class LoraModem {
 public:
  enum class Phase {
    Off,          // UART desligada
    Probing,      // AT -> AT_OK
    ReadingEui,   // AT+DEUI=?
    CheckingClass,// AT+CLASS=? (e AT+CLASS=C se preciso)
    CheckingJoin, // AT+NJS=?
    Joining,      // AT+JOIN
    JoinBackoff,  // espera antes de nova tentativa de JOIN
    Joined,       // pronto: recebe downlinks (classe C) e envia uplinks
    NoModem,      // nao respondeu ao AT apos as tentativas
  };

  using RxHandler = void (*)(const char *line);

  void begin(HardwareSerial &serial, int rxPin, int txPin, RxHandler onRx);
  void end();
  void loop();

  // Envia uplink binario (hex) quando estiver Joined. Retorna false se ocupado.
  bool sendHex(uint8_t port, const char *hex);
  // Injeta uma linha como se tivesse vindo do modem (teste pela Serial USB).
  void injectLine(const char *line);
  // Recomeca a deteccao (usado na recuperacao do estado de erro).
  void restart();

  Phase phase() const { return phase_; }
  const char *phaseText() const;
  const char *devEui() const { return devEui_; }
  bool hasDevEui() const { return devEui_[0] != '\0'; }
  int lastRssi() const { return lastRssi_; }
  int lastSnr() const { return lastSnr_; }
  unsigned long lastRxAt() const { return lastRxAt_; }
  uint8_t joinFailures() const { return joinFailures_; }

 private:
  void send(const char *command, unsigned long timeoutMs);
  void handleLine(char *line);
  void handleTimeout();
  void enter(Phase phase);

  HardwareSerial *serial_ = nullptr;
  RxHandler onRx_ = nullptr;
  Phase phase_ = Phase::Off;
  char line_[160];
  size_t lineLength_ = 0;
  char lastCommand_[96] = "";
  bool waiting_ = false;
  unsigned long sentAt_ = 0;
  unsigned long timeoutMs_ = 0;
  unsigned long phaseAt_ = 0;
  uint8_t attempts_ = 0;
  uint8_t joinFailures_ = 0;
  bool classChanged_ = false;
  char devEui_[24] = "";
  int lastRssi_ = 0;
  int lastSnr_ = 0;
  unsigned long lastRxAt_ = 0;
};
