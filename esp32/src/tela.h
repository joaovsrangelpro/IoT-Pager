// Telas do pager no e-paper WeAct 2,9" (296x128, controlador SSD1680,
// GxEPD2_290_T94_V2), ligado como no material de ENG4051:
// CS 10, DC 14, RST 15, BUSY 16, SCK 12, MOSI 11 (SPI padrao do ESP32-S3).
#pragma once

#include <Arduino.h>

#include "pager_protocol.h"

struct TelaWifi {
  String device;
  uint32_t establishmentId;
  bool configured;
  bool softAp;        // true: ponto de acesso do pager; false: rede do local
  String ssid;
  String password;    // somente para o SoftAP (mostrada na tela)
  String ip;
  String status;      // CONECTADO, CONECTANDO, SEM REDE...
};

struct TelaLora {
  String device;
  uint32_t establishmentId;
  bool hasData;
  uint16_t position;
  pager::QueueStatus status;
  String link;        // estado do modem/sinal
  String updated;     // horario ou tempo desde a ultima atualizacao
};

namespace tela {

void begin();
bool present();  // false se o BUSY nunca ficou ativo (tela ausente)
void showWifi(const TelaWifi &info);
void showLora(const TelaLora &info);
void showError(const String &title, const String &detail, const String &hint);

}  // namespace tela
