#include "lora_modem.h"

#include "pager_protocol.h"

namespace {
constexpr unsigned long kCommandTimeoutMs = 1500;
constexpr unsigned long kJoinTimeoutMs = 60000;
constexpr uint8_t kProbeAttempts = 3;
// Espera entre tentativas de JOIN: 30 s, 60 s, 120 s, ... ate 10 min.
unsigned long joinBackoffMs(uint8_t failures) {
  uint8_t shift = failures == 0 ? 0 : (failures > 6 ? 5 : failures - 1);
  unsigned long delayMs = 30000UL << shift;
  return delayMs > 600000UL ? 600000UL : delayMs;
}
bool startsWith(const char *text, const char *prefix) {
  return strncmp(text, prefix, strlen(prefix)) == 0;
}
}  // namespace

void LoraModem::begin(HardwareSerial &serial, int rxPin, int txPin,
                      RxHandler onRx, bool allowNetwork) {
  serial_ = &serial;
  onRx_ = onRx;
  allowNetwork_ = allowNetwork;
  serial_->begin(9600, SERIAL_8N1, rxPin, txPin);
  devEui_[0] = '\0';
  joinFailures_ = 0;
  restart();
}

void LoraModem::end() {
  if (serial_) serial_->end();
  waiting_ = false;
  phase_ = Phase::Off;
}

void LoraModem::restart() {
  attempts_ = 0;
  line_.reset();
  lastRxAt_ = 0;
  classChanged_ = awaitingClassSet_ = false;
  enter(Phase::Probing);
}

void LoraModem::enter(Phase phase) {
  phase_ = phase;
  phaseAt_ = millis();
  waiting_ = false;
  switch (phase) {
    case Phase::Probing: send("AT", kCommandTimeoutMs); break;
    case Phase::ReadingEui: send("AT+DEUI=?", kCommandTimeoutMs); break;
    case Phase::CheckingClass: send("AT+CLASS=?", kCommandTimeoutMs); break;
    case Phase::CheckingJoin: send("AT+NJS=?", kCommandTimeoutMs); break;
    case Phase::Joining: send("AT+JOIN", kJoinTimeoutMs); break;
    default: break;
  }
  Serial.printf("[LoRa] fase: %s\n", phaseText());
}

void LoraModem::send(const char *command, unsigned long timeoutMs) {
  if (!serial_) return;
  strlcpy(lastCommand_, command, sizeof(lastCommand_));
  serial_->print(command);
  serial_->print("\r\n");
  waiting_ = true;
  sentAt_ = millis();
  timeoutMs_ = timeoutMs;
  Serial.printf("[LoRa] > %s\n", command);
}

bool LoraModem::sendHex(uint8_t port, const char *hex) {
  if (phase_ != Phase::Joined || waiting_) return false;
  char command[96];
  int size = snprintf(command, sizeof(command), "AT+SENDB=%u:%s", port, hex);
  if (size < 0 || size >= int(sizeof(command))) return false;
  send(command, 10000);
  return true;
}

void LoraModem::loop() {
  if (!serial_ || phase_ == Phase::Off || phase_ == Phase::NoModem) return;
  // Limite de trabalho por passagem, mesmo sob ruído contínuo na UART.
  for (unsigned bytes = 0; bytes < 192 && serial_->available(); ++bytes) {
    auto outcome = line_.feed(char(serial_->read()));
    if (outcome == LineResult::Ready) handleLine(line_.data());
    else if (outcome == LineResult::Discarded) ++invalidLines_;
  }
  unsigned long now = millis();
  if (waiting_ && now - sentAt_ >= timeoutMs_) {
    waiting_ = false;
    handleTimeout();
  }
  if (phase_ == Phase::JoinBackoff && now - phaseAt_ >= joinBackoffMs(joinFailures_)) {
    classChanged_ = awaitingClassSet_ = false;
    enter(Phase::CheckingClass);
  }
}

void LoraModem::handleTimeout() {
  Serial.printf("[LoRa] sem resposta para '%s'\n", lastCommand_);
  switch (phase_) {
    case Phase::Probing:
      if (++attempts_ < kProbeAttempts) {
        send("AT", kCommandTimeoutMs);
      } else {
        phase_ = Phase::NoModem;
        // Libera os pinos: o GPIO48 tambem e o LED RGB da placa e nao deve
        // ficar recebendo o sinal da UART sem modem.
        serial_->end();
        Serial.println("[LoRa] modem nao respondeu (verifique GPIO47/48, 9600 baud e alimentacao).");
      }
      break;
    case Phase::ReadingEui:
      enter(allowNetwork_ ? Phase::CheckingClass : Phase::Identified);
      break;
    case Phase::CheckingClass:
    case Phase::CheckingJoin:
      ++joinFailures_;
      enter(Phase::JoinBackoff);
      break;
    case Phase::Joining:
      joinFailures_++;
      enter(Phase::JoinBackoff);
      break;
    case Phase::Joined:
      // Uma UART sem resposta invalida o enlace até nova detecção.
      restart();
      break;
    default:
      break;
  }
}

void LoraModem::handleLine(char *line) {
  // Remove espacos nas pontas.
  while (*line == ' ') line++;
  size_t n = strlen(line);
  while (n && line[n - 1] == ' ') line[--n] = '\0';
  if (!n) return;
  if (strcmp(line, lastCommand_) == 0) return;  // eco do comando

  if (startsWith(line, "RX:")) {
    pager::RxFrame frame;
    if (!pager::parseRxLine(line, frame)) {
      ++invalidLines_;
      return;
    }
    lastRssi_ = frame.rssi;
    lastRxAt_ = millis();
    if (onRx_) onRx_(frame);
    return;
  }

  switch (phase_) {
    case Phase::Probing:
      if (startsWith(line, "AT_OK")) enter(Phase::ReadingEui);
      break;
    case Phase::ReadingEui: {
      if (pager::normalizeDevEui(line, devEui_)) {
        Serial.printf("[LoRa] DevEUI: %s\n", devEui_);
        enter(allowNetwork_ ? Phase::CheckingClass : Phase::Identified);
      } else if (startsWith(line, "AT_")) {
        enter(allowNetwork_ ? Phase::CheckingClass : Phase::Identified);  // erro: segue sem DevEUI
      }
      break;
    }
    case Phase::CheckingClass:
      if (strcmp(line, "C") == 0) {
        enter(Phase::CheckingJoin);
      } else if (strcmp(line, "A") == 0 || strcmp(line, "B") == 0) {
        // Classe C: o pager escuta continuamente e recebe a fila sem
        // precisar transmitir antes (na classe A so recebe apos um uplink).
        if (!classChanged_) {
          classChanged_ = awaitingClassSet_ = true;
          send("AT+CLASS=C", kCommandTimeoutMs);
        }
      } else if (startsWith(line, "AT_OK") && awaitingClassSet_) {
        awaitingClassSet_ = false;
        send("AT+CLASS=?", kCommandTimeoutMs);  // só segue após confirmação C
      } else if (startsWith(line, "AT_") && !startsWith(line, "AT_OK")) {
        ++joinFailures_;
        enter(Phase::JoinBackoff);
      }
      break;
    case Phase::CheckingJoin:
      if (strcmp(line, "1") == 0) {
        joinFailures_ = 0;
        enter(Phase::Joined);
      } else if (strcmp(line, "0") == 0) {
        enter(Phase::Joining);
      }
      break;
    case Phase::Joining:
      if (startsWith(line, "AT_JOIN_OK") || startsWith(line, "AT_ALREADY_JOINED")) {
        joinFailures_ = 0;
        enter(Phase::Joined);
      } else if (startsWith(line, "AT_JOIN_ERROR")) {
        joinFailures_++;
        enter(Phase::JoinBackoff);
      }
      break;
    case Phase::Joined:
      if (startsWith(line, "AT_TX_OK") || startsWith(line, "AT_OK")) {
        waiting_ = false;
      } else if (startsWith(line, "AT_NO_NETWORK")) {
        waiting_ = false;
        joinFailures_ = 1;
        enter(Phase::JoinBackoff);
      } else if (startsWith(line, "AT_")) {
        waiting_ = false;  // outro erro de envio; o uplink e opcional
      }
      break;
    default:
      break;
  }
}

const char *LoraModem::phaseText() const {
  switch (phase_) {
    case Phase::Off: return "desligado";
    case Phase::Probing: return "detectando modem";
    case Phase::ReadingEui: return "lendo DevEUI";
    case Phase::Identified: return "UART detectada; rádio desabilitado";
    case Phase::CheckingClass: return "conferindo classe";
    case Phase::CheckingJoin: return "conferindo rede";
    case Phase::Joining: return "conectando (JOIN)";
    case Phase::JoinBackoff: return "aguardando nova tentativa";
    case Phase::Joined: return "conectado";
    case Phase::NoModem: return "modem ausente";
  }
  return "?";
}
