// Telas do pager no e-paper WeAct 2,9" (296x128, controlador SSD1680,
// GxEPD2_290_T94_V2), ligado como no material de ENG4051:
// CS 10, DC 14, RST 15, BUSY 16, SCK 12, MOSI 11 (SPI padrao do ESP32-S3).
#pragma once

#include <Arduino.h>

#include "pager_session.h"

struct TelaWifi {
  String device;
  uint64_t establishmentId;
  String establishment;
  bool configured;
  bool softAp;        // true: ponto de acesso do pager; false: rede do local
  String ssid;
  String password;    // somente para o SoftAP (mostrada na tela)
  String ip;
  String status;      // CONECTADO, CONECTANDO, SEM REDE...
};

struct TelaLora {
  String device;
  String establishment;
  pager::Screen screen;
  uint16_t position;
  uint16_t groups;
  uint8_t waitMinutes;
  String qrUrl;
  String link;
  String clock;
  String servedAt;
  uint8_t remainingMinutes;
  uint16_t callTimeout;
  uint32_t callEnd;
  bool timedCall;
};

namespace tela {

void begin();
uint32_t stackFree();
uint32_t updates();
uint32_t failures();
bool present();  // false se o BUSY nunca ficou ativo (tela ausente)
void showWifi(const TelaWifi &info);
void showLora(const TelaLora &info);
void showError(const String &title, const String &detail, const String &hint);

}  // namespace tela
