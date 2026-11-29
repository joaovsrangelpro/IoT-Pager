#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_flash.h>
#include <esp_ota_ops.h>
#include <esp_sntp.h>

#include "bounded_web_server.h"
#include <Preferences.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <stdint.h>
#include <time.h>

#include "lora_modem.h"
#include "pager_protocol.h"
#include "pager_pins.h"
#include "pager_session.h"
#include "pager_outputs.h"
#include "tela.h"

// Placa fisica: credenciais locais em include/wifi_secrets.h (fora do Git).
// Wokwi (ambiente meta3): rede simulada aberta Wokwi-GUEST no canal 6.
// Credenciais salvas pela pagina (NVS) tem prioridade sobre as do arquivo.
#ifdef PAGER_PLACA_FISICA
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#else
#warning "include/wifi_secrets.h ausente: configure o Wi-Fi pelo SoftAP do pager."
#endif
#endif

constexpr unsigned long kStaTimeoutMs = 20000;     // antes de abrir o SoftAP
constexpr unsigned long kApGraceMs = 120000;       // AP apos conectar na rede
constexpr unsigned long kStaLostMs = 30000;        // queda antes de reabrir AP
constexpr unsigned long kLongPressMs = 3000;       // botao: voltar a config
#ifndef PAGER_HEARTBEAT_MINUTES
#define PAGER_HEARTBEAT_MINUTES 15
#endif
static_assert(PAGER_HEARTBEAT_MINUTES >= 5 && PAGER_HEARTBEAT_MINUTES <= 720);
constexpr unsigned long kHeartbeatMs = PAGER_HEARTBEAT_MINUTES * 60000UL;
constexpr unsigned long kStableUptimeMs = 60000;   // zera contador de falhas
constexpr uint32_t kCrashLimit = 3;

enum class DeviceMode : uint8_t {
  WIFI_CONFIG,     // sem a rede do local: SoftAP para provisionamento
  WIFI_CONNECTED,  // na rede do local: diagnostico e configuracao
  LORA_OPERATION,  // Wi-Fi desligado: fila pelo LoRa no e-paper
  ERROR,
};

BoundedWebServer server(80);
Preferences preferences;
LoraModem modem;

String deviceName = "ESP32-01";
String establishmentName, qrUrl;
uint64_t establishmentId = 1;
bool nvsAvailable = false;
bool radioEnabled = false;
bool configSaved = false;  // nome e estabelecimento ja gravados na NVS
bool restartRequested = false;
unsigned long restartRequestedAt = 0;

DeviceMode mode = DeviceMode::WIFI_CONFIG;
DeviceMode errorReturnMode = DeviceMode::WIFI_CONFIG;
String errorTitle, errorDetail;
unsigned long errorAt = 0;
unsigned long errorRetryMs = 60000;
bool loraRequested = false;
unsigned long loraRequestedAt = 0;

String wifiSsid, wifiPassword;  // rede do estabelecimento
String apSsid, apPassword;      // SoftAP do proprio pager
bool apActive = false;
bool serverStarted = false;
unsigned long staStartedAt = 0;
unsigned long staLostAt = 0;
unsigned long connectedAt = 0;

pager::Session queueSession;
bool helloSent = false;
bool joinedBefore = false;
bool wasJoined = false;
unsigned long lastHelloAt = 0;
uint8_t syncAttempts = 0;
bool diagnostics = false;
bool diagnosticScreen = false;
pager::Screen testScreen = pager::Screen::Connecting;
pager::Session testSession;
uint32_t diagnosticAt = 0;

bool botaoPressionado = false;
unsigned long botaoDesde = 0;
bool botaoLongoTratado = false;

// Contador de reinicios por falha; sobrevive ao reset por software.
RTC_NOINIT_ATTR uint32_t crashMagic;
RTC_NOINIT_ATTR uint32_t crashCount;
bool crashCountCleared = false;

LineBuffer<160> serialLine;
uint32_t uplinks = 0, rxAccepted = 0, rxRejected = 0, reconnects = 0;
bool displayTest = false;
#ifdef PAGER_WOKWI_SIMULATION
bool simulatedRadio = false;
bool simulatedLink = false;
#endif
bool memoryTrace = false;
uint32_t lastMemorySample = 0;
constexpr uint32_t kInternalByteHeap = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

const char *resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "externo";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default: return "outro";
  }
}

void resourceStatus(char *buffer, size_t size) {
  uint32_t flashPhysical = 0;
  esp_flash_get_physical_size(nullptr, &flashPhysical);
  const auto *partition = esp_ota_get_running_partition();
  snprintf(buffer, size,
           "reset=%s flash_config=%lu flash_fisica=%lu app_particao=%lu cpu_mhz=%lu psram_init=%u psram_total=%lu psram_livre=%lu "
           "heap8_total=%zu heap8_livre=%zu interno_total=%zu interno_livre=%zu interno_min=%zu bloco_max=%zu "
           "stack_loop=%lu stack_tela=%lu stack_saidas=%lu reconexoes_lora=%lu uplinks_uart=%lu rx_ok=%lu rx_rejeitados=%lu "
           "uart_invalidas=%lu tela_refresh=%lu tela_falhas=%lu motor_habilitado=%u\n",
           resetReason(), static_cast<unsigned long>(ESP.getFlashChipSize()),
           static_cast<unsigned long>(flashPhysical),
           static_cast<unsigned long>(partition ? partition->size : 0),
           static_cast<unsigned long>(ESP.getCpuFreqMHz()), unsigned(psramFound()),
           static_cast<unsigned long>(ESP.getPsramSize()), static_cast<unsigned long>(ESP.getFreePsram()),
           heap_caps_get_total_size(MALLOC_CAP_8BIT), heap_caps_get_free_size(MALLOC_CAP_8BIT),
           heap_caps_get_total_size(kInternalByteHeap), heap_caps_get_free_size(kInternalByteHeap),
           heap_caps_get_minimum_free_size(kInternalByteHeap), heap_caps_get_largest_free_block(kInternalByteHeap),
           static_cast<unsigned long>(uxTaskGetStackHighWaterMark(nullptr)),
           static_cast<unsigned long>(tela::stackFree()), static_cast<unsigned long>(outputs::stackFree()),
           static_cast<unsigned long>(reconnects), static_cast<unsigned long>(uplinks),
           static_cast<unsigned long>(rxAccepted), static_cast<unsigned long>(rxRejected),
           static_cast<unsigned long>(modem.invalidLines()), static_cast<unsigned long>(tela::updates()),
           static_cast<unsigned long>(tela::failures()), unsigned(kMotorEnabled));
}

void imprimirRecursos() {
  char buffer[640];
  resourceStatus(buffer, sizeof(buffer));
  Serial.print(buffer);
}

void mostrarRecursos() {
  char buffer[640];
  resourceStatus(buffer, sizeof(buffer));
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/plain; charset=utf-8", buffer);
}


bool lerId(const String &text, uint64_t &value) {
  if (text.isEmpty() || text.length() > 19) return false;
  uint64_t number = 0;
  for (size_t i = 0; i < text.length(); i++) {
    if (text[i] < '0' || text[i] > '9') return false;
    uint32_t digit = text[i] - '0';
    if (number > (uint64_t(INT64_MAX) - digit) / 10) return false;
    number = number * 10 + digit;
  }
  if (number == 0) return false;
  value = number;
  return true;
}

bool nomeValido(const String &name) {
  // Conta caracteres UTF-8, permitindo nomes com acentos.
  size_t characters = 0;
  for (size_t i = 0; i < name.length();) {
    uint8_t first = static_cast<uint8_t>(name[i++]);
    uint32_t codepoint;
    size_t extra;
    if (first < 0x80) { codepoint = first; extra = 0; }
    else if (first >= 0xC2 && first <= 0xDF) { codepoint = first & 0x1F; extra = 1; }
    else if (first >= 0xE0 && first <= 0xEF) { codepoint = first & 0x0F; extra = 2; }
    else if (first >= 0xF0 && first <= 0xF4) { codepoint = first & 0x07; extra = 3; }
    else return false;
    if (i + extra > name.length()) return false;
    for (size_t j = 0; j < extra; j++) {
      uint8_t next = static_cast<uint8_t>(name[i++]);
      if ((next & 0xC0) != 0x80) return false;
      codepoint = (codepoint << 6) | (next & 0x3F);
    }
    if ((extra == 2 && codepoint < 0x800) ||
        (extra == 3 && codepoint < 0x10000) || codepoint > 0x10FFFF ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF)) return false;
    if (codepoint < 0x20 || codepoint == 0x7F) return false;
    if (++characters > 32) return false;
  }
  return characters > 0;
}

String escaparHtml(String text) {
  text.replace("&", "&amp;");
  text.replace("<", "&lt;");
  text.replace(">", "&gt;");
  text.replace("\"", "&quot;");
  text.replace("'", "&#39;");
  return text;
}


const char *modeText(DeviceMode value) {
  switch (value) {
    case DeviceMode::WIFI_CONFIG: return "WIFI_CONFIG";
    case DeviceMode::WIFI_CONNECTED: return "WIFI_CONNECTED";
    case DeviceMode::LORA_OPERATION: return "LORA_OPERATION";
    case DeviceMode::ERROR: return "ERROR";
  }
  return "?";
}

bool horaValida() { return time(nullptr) > 1700000000; }

void salvarModo(bool lora) {
  if (nvsAvailable) preferences.putUChar("mode", lora ? 1 : 0);
}

bool urlValida(const String &url) {
  if (url.isEmpty()) return true;
  if (url.length() > 60) return false;
  size_t start = 0;
  if (url.startsWith("https://t.me/")) start = 13;
  else if (url.startsWith("https://telegram.me/")) start = 20;
#ifdef PAGER_ALLOW_QR_TEST_URL
  else if (url.startsWith("https://example.test/")) start = 21;
#endif
  if (!start || start == url.length()) return false;
  for (size_t i = start; i < url.length(); ++i) {
    unsigned char c = url[i];
    if (!c || (!isalnum(c) && !strchr("_-./?=&+", c))) return false;
  }
  return true;
}

void carregarConfiguracoes() {
  nvsAvailable = preferences.begin("pager", false);
  if (!nvsAvailable) {
    Serial.println("Falha ao abrir NVS; usando valores padrao.");
    return;
  }
  if (!preferences.isKey("config")) {
    Serial.println("NVS sem configuracao; usando valores padrao.");
    return;
  }
  char stored[341];
  if (!preferences.getString("config", stored, sizeof(stored))) return;
  String saved(stored);
  int separator = saved.indexOf('\n');
  uint64_t savedId;
  int nameEnd = saved.indexOf('\n', separator + 1);
  int placeEnd = nameEnd < 0 ? -1 : saved.indexOf('\n', nameEnd + 1);
  String savedName = nameEnd < 0 ? saved.substring(separator + 1)
                                : saved.substring(separator + 1, nameEnd);
  if (separator < 1 || !lerId(saved.substring(0, separator), savedId) ||
      !nomeValido(savedName)) {
    Serial.println("Configuracao NVS invalida; usando valores padrao.");
    return;
  }
  deviceName = savedName;
  establishmentId = savedId;
  if (placeEnd >= 0) {
    String place = saved.substring(nameEnd + 1, placeEnd);
    int urlEnd = saved.indexOf('\n', placeEnd + 1);
    String url = urlEnd < 0 ? saved.substring(placeEnd + 1) : saved.substring(placeEnd + 1, urlEnd);
    radioEnabled = urlEnd >= 0 && saved.substring(urlEnd + 1) == "1";
    if (nomeValido(place)) establishmentName = place;
    if (urlValida(url)) qrUrl = url;
  }
  configSaved = true;
  Serial.println("Configuracoes recuperadas da NVS.");
}

void carregarEstadoExtra() {
  if (nvsAvailable) {
    char stored[97];
    if (preferences.isKey("wifi") && preferences.getString("wifi", stored, sizeof(stored))) {
      char *split = strchr(stored, '\n');
      if (split) {
        *split = '\0';
        wifiSsid = stored;
        wifiPassword = split + 1;
      }
    } else {
      if (preferences.isKey("wifi_ssid") && preferences.getString("wifi_ssid", stored, 33)) wifiSsid = stored;
      if (preferences.isKey("wifi_pass") && preferences.getString("wifi_pass", stored, 64)) wifiPassword = stored;
    }
    if (preferences.isKey("ap_pass") && preferences.getString("ap_pass", stored, 9)) apPassword = stored;
  }
#if defined(PAGER_PLACA_FISICA) && defined(WIFI_SSID)
  if (wifiSsid.isEmpty()) {
    wifiSsid = WIFI_SSID;
    wifiPassword = WIFI_PASSWORD;
  }
#endif
  if (apPassword.length() != 8) {
    // Senha do SoftAP gerada uma vez por placa e exibida no e-paper/serial.
    char generated[9];
    snprintf(generated, sizeof(generated), "%08lu",
             static_cast<unsigned long>(esp_random() % 100000000UL));
    apPassword = generated;
    if (nvsAvailable) preferences.putString("ap_pass", apPassword);
  }
  uint8_t mac[6];
  esp_efuse_mac_get_default(mac);
  char name[20];
  snprintf(name, sizeof(name), "Pager-%02X%02X", mac[4], mac[5]);
  apSsid = name;
}

// ---------------------------------------------------------------- Wi-Fi

void entrarErro(const String &title, const String &detail, DeviceMode retryMode);
void tratarDownlink(const pager::RxFrame &frame);

bool temRede() {
#ifdef PAGER_PLACA_FISICA
  return !wifiSsid.isEmpty();
#else
  return true;  // Wokwi-GUEST
#endif
}

void iniciarServidor() {
  if (serverStarted) return;
  server.begin();
  serverStarted = true;
  Serial.println("HTTP na porta 80.");
}

void abrirSoftAp() {
  if (apActive) return;
  WiFi.mode(temRede() ? WIFI_AP_STA : WIFI_AP);
  if (!WiFi.softAP(apSsid.c_str(), apPassword.c_str())) {
    Serial.println("Falha ao iniciar o SoftAP.");
    if (!temRede()) {
      entrarErro("Falha no Wi-Fi", "SoftAP nao iniciou", DeviceMode::WIFI_CONFIG);
    }
    return;
  }
  apActive = true;
  Serial.printf("SoftAP \"%s\" ativo. Acesse: http://%s/\n",
                apSsid.c_str(),
                WiFi.softAPIP().toString().c_str());
}

void fecharSoftAp() {
  if (!apActive) return;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apActive = false;
  Serial.println("SoftAP encerrado; acesso pela rede do estabelecimento.");
}

void conectarWiFi() {
  if (!temRede()) {
    Serial.println("Wi-Fi do estabelecimento nao configurado; use o SoftAP.");
    return;
  }
  WiFi.setAutoReconnect(true);
  if (apActive) WiFi.mode(WIFI_AP_STA);
#ifdef PAGER_PLACA_FISICA
  WiFi.begin(wifiSsid.c_str(), wifiPassword.c_str());
  Serial.printf("Conectando ao Wi-Fi \"%s\"...\n", wifiSsid.c_str());
#else
  WiFi.begin("Wokwi-GUEST", "", 6);
  Serial.println("Conectando ao Wi-Fi...");
#endif
  staStartedAt = millis();
}

String redeAtual() {
#ifdef PAGER_PLACA_FISICA
  return wifiSsid;
#else
  return "Wokwi-GUEST";
#endif
}

void entrarWifi() {
#ifdef PAGER_WOKWI_SIMULATION
  simulatedRadio = simulatedLink = false;
#endif
  outputs::set(outputs::Mode::Off);
  diagnosticScreen = displayTest = false;
  diagnostics = false;
  queueSession = {};
  modem.end();
  mode = DeviceMode::WIFI_CONFIG;
  salvarModo(false);
  apActive = false;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  conectarWiFi();
  if (!temRede()) abrirSoftAp();
  iniciarServidor();
  // No Wi-Fi, a UART identifica o dispositivo sem instruir o modem a transmitir.
  modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink, false);
  Serial.printf("Modo: %s\n", modeText(mode));
}

void entrarErro(const String &title, const String &detail, DeviceMode retryMode) {
  outputs::set(outputs::Mode::Off);
  queueSession.disconnect();
  mode = DeviceMode::ERROR;
  errorTitle = title;
  errorDetail = detail;
  errorReturnMode = retryMode;
  errorAt = millis();
  Serial.printf("[ERRO] %s: %s (nova tentativa em %lu s)\n", title.c_str(),
                detail.c_str(), errorRetryMs / 1000);
}

// ---------------------------------------------------------------- LoRa

bool radioReady() {
#ifdef PAGER_WOKWI_SIMULATION
  if (simulatedRadio) return simulatedLink;
#endif
  return modem.phase() == LoraModem::Phase::Joined;
}

void atualizarSaidas(unsigned long now) {
  if (mode != DeviceMode::LORA_OPERATION) return;
  using outputs::Mode;
  if (!radioReady()) outputs::set(Mode::Off);
  else if (queueSession.screen(now) == pager::Screen::Called) {
    outputs::setAt(Mode::Called, queueSession.alertRemaining(now), now);
  } else if (queueSession.screen(now) == pager::Screen::Waiting) {
    outputs::set(Mode::Waiting, 5000);
  } else outputs::set(Mode::Off);
}

void rejeitarDownlink(const pager::RxFrame &frame, const char *reason) {
  ++rxRejected;
  static uint32_t lastReport = 0;
  uint32_t now = millis();
  if (rxRejected == 1 || now - lastReport >= 2000) {
    Serial.printf("[RX] rejeitado port=%d bytes=%u motivo=%s total=%lu\n", frame.port,
                  unsigned(frame.size), reason, static_cast<unsigned long>(rxRejected));
    lastReport = now;
  }
}

void tratarDownlink(const pager::RxFrame &frame) {
  if (mode != DeviceMode::LORA_OPERATION || !radioReady()) return;
  pager::Snapshot snapshot;
  auto result = pager::decodeSnapshot(frame, establishmentId, snapshot);
  if (result != pager::DecodeResult::Ok) {
    rejeitarDownlink(frame, pager::decodeResultText(result));
    if (frame.port == pager::kDownlinkPort && result != pager::DecodeResult::OtherEstablishment) {
      queueSession.invalidate();
      outputs::set(outputs::Mode::Off);
    }
    return;
  }
  unsigned long now = millis();
  if (!queueSession.accept(snapshot, now, horaValida() ? uint32_t(time(nullptr)) : 0)) {
    rejeitarDownlink(frame, "sessão, timestamp ou ordem");
    return;
  }
  ++rxAccepted;
  syncAttempts = 0;
  atualizarSaidas(now);
  Serial.printf("[RX] epoch=%lu port=%d bytes=%u entrada=%llu pos=%u estado=%s\n",
                static_cast<unsigned long>(snapshot.serverEpoch), frame.port, unsigned(frame.size),
                static_cast<unsigned long long>(snapshot.entryId), snapshot.position,
                pager::statusText(snapshot.status));
}

void entrarLora() {
  outputs::set(outputs::Mode::Off);
  diagnostics = diagnosticScreen = displayTest = false;
  queueSession = {};
  wasJoined = joinedBefore = false;
  syncAttempts = 0;
  server.stop();
  serverStarted = false;
  if (esp_sntp_enabled()) esp_sntp_stop();
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  apActive = false;
  mode = DeviceMode::LORA_OPERATION;
  helloSent = false;
  modem.end();
#ifdef PAGER_WOKWI_SIMULATION
  if (simulatedRadio) {
    Serial.println("Modo: LORA_OPERATION (Wokwi, sem rádio)");
    return;
  }
#endif
  salvarModo(true);
  modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink, true);
  Serial.printf("Modo: %s (Wi-Fi desligado)\n", modeText(mode));
}

void enviarPresenca(uint8_t reason) {
  uint32_t nonce = esp_random();
  if (nonce == 0) nonce = 1;
  char hex[2 * pager::kPresenceSize + 1];
  pager::encodePresenceHex(establishmentId, nonce, reason, hex);
  if (modem.sendHex(pager::kUplinkPort, hex)) {
    ++uplinks;
    helloSent = true;
    lastHelloAt = millis();
    queueSession.challenge(nonce, lastHelloAt);
    if (syncAttempts < 3) ++syncAttempts;
  }
}

String horario(uint32_t epoch) {
  if (!epoch) return "--:--";
  time_t t = epoch;
  struct tm local;
  localtime_r(&t, &local);
  char buffer[8];
  strftime(buffer, sizeof(buffer), "%H:%M", &local);
  return buffer;
}

String textoEnlace();

TelaLora dadosTela(const pager::Session &session, pager::Screen screen, unsigned long now) {
  const auto &snapshot = session.latest();
  TelaLora info;
  info.device = deviceName;
  info.establishment = establishmentName.length() ? establishmentName : "Estab. " + String(establishmentId);
  info.screen = screen;
  info.position = snapshot.position;
  info.groups = snapshot.groups;
  info.waitMinutes = snapshot.serverEpoch ? snapshot.waitMinutes : pager::kUnknownWait;
  info.qrUrl = qrUrl;
  info.link = textoEnlace();
  info.clock = horario(session.clock(now) ? session.clock(now) :
                       (horaValida() ? uint32_t(time(nullptr)) : 0));
  info.servedAt = horario(snapshot.serverEpoch - snapshot.servedAge);
  info.callTimeout = snapshot.callTimeout;
  uint32_t remaining = session.alertRemaining(now);
  info.remainingMinutes = (remaining + 59999) / 60000;
  info.timedCall = screen == pager::Screen::Called && snapshot.serverEpoch;
  info.callEnd = info.timedCall ? now + remaining : 0;
  return info;
}

String textoEnlace() {
#ifdef PAGER_WOKWI_SIMULATION
  if (simulatedRadio) return simulatedLink ? "WOKWI" : "SEM REDE";
#endif
  switch (modem.phase()) {
    case LoraModem::Phase::Joined:
      if (modem.lastRxAt()) return "RECEBENDO " + String(modem.lastRssi()) + " dBm";
      return "CONECTADO";
    case LoraModem::Phase::NoModem: return "SEM MODEM";
    case LoraModem::Phase::JoinBackoff: return "SEM REDE";
    default: return "CONECTANDO";
  }
}

// ---------------------------------------------------------------- Tela

void atualizarTela() {
  unsigned long now = millis();
  if (displayTest) return;
  if (diagnosticScreen) {
    auto info = dadosTela(testSession, testScreen, now);
    info.link = "DIAGNÓSTICO";
    if (!testSession.latest().serverEpoch) {
      info.position = 2;
      info.groups = 6;
      info.waitMinutes = 8;
      info.servedAt = "12:00";
      info.remainingMinutes = 2;
      info.callTimeout = 120;
    }
    tela::showLora(info);
    return;
  }
  switch (mode) {
    case DeviceMode::WIFI_CONFIG:
    case DeviceMode::WIFI_CONNECTED: {
      TelaWifi info;
      info.device = deviceName;
      info.establishmentId = establishmentId;
      info.establishment = establishmentName;
      info.configured = configSaved;
      bool connected = mode == DeviceMode::WIFI_CONNECTED;
      info.softAp = !connected && apActive;
      info.ssid = info.softAp ? apSsid : (temRede() ? redeAtual() : String("-"));
      info.password = info.softAp ? apPassword : "";
      info.ip = connected ? WiFi.localIP().toString()
                          : (apActive ? WiFi.softAPIP().toString() : String("-"));
      info.status = connected ? "CONECTADO" : (apActive ? "AGUARDANDO CONFIG" : "CONECTANDO");
      tela::showWifi(info);
      break;
    }
    case DeviceMode::LORA_OPERATION:
      tela::showLora(dadosTela(queueSession, queueSession.screen(now), now));
      break;
    case DeviceMode::ERROR:
      tela::showError(errorTitle, errorDetail,
                      "Segure o botao central 3 s para configurar");
      break;
  }
}

// ---------------------------------------------------------------- Web

void mostrarPagina() {
  String page = R"HTML(<!doctype html>
<html lang="pt-BR">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>IoT Pager - Configurações</title></head>
<body>
<h1>IoT Pager - Configurações</h1>
<form method="post" action="/config">
<p><label>Nome do dispositivo:<br>
<input name="device_name" maxlength="32" required value=")HTML";
  page += escaparHtml(deviceName);
  page += R"HTML("></label></p>
<p><label>ID do estabelecimento:<br>
<input name="establishment_id" inputmode="numeric" pattern="[0-9]{1,19}" maxlength="19" required value=")HTML";
  page += String(establishmentId);
  page += R"HTML("></label></p>
<p><label>Nome do estabelecimento (opcional):<br>
<input name="establishment_name" maxlength="32" value=")HTML";
  page += escaparHtml(establishmentName);
  page += R"HTML("></label></p>
<p><label>Link público do Telegram para o QR Code (HTTPS, opcional):<br>
<input name="qr_url" type="url" maxlength="60" value=")HTML";
  page += escaparHtml(qrUrl);
  page += R"HTML("></label></p>
<p><label><input type="checkbox" name="radio_enabled" value="1")HTML";
  if (radioEnabled) page += " checked";
  page += R"HTML(> Habilitar LoRaWAN após conferir região, perfil de rádio e classe C</label></p>
<button type="submit">Salvar configurações</button>
</form>
<h2>Rede Wi-Fi do estabelecimento</h2>
<p>Modo atual: )HTML";
  page += modeText(mode);
  page += mode == DeviceMode::WIFI_CONNECTED
              ? " — conectado a " + escaparHtml(redeAtual()) + " (" + WiFi.localIP().toString() + ")"
              : String(" — sem conexão com a rede do estabelecimento");
  page += R"HTML(</p>
<form method="post" action="/wifi">
<p><label>Rede (SSID, 2,4 GHz):<br>
<input name="ssid" maxlength="32" required value=")HTML";
  page += escaparHtml(wifiSsid);
  page += R"HTML("></label></p>
<p><label>Senha (vazia para rede aberta):<br>
<input name="password" type="password" maxlength="63"></label></p>
<button type="submit">Salvar e conectar</button>
</form>
<h2>Modem LoRa</h2>
<p>Estado: )HTML";
  page += modem.phaseText();
  page += "<br>DevEUI: ";
  page += modem.hasDevEui() ? String(modem.devEui()) : String("não lido");
  page += R"HTML(</p>
<form method="post" action="/mode/lora">
<button type="submit">Finalizar configuração e ativar modo LoRa</button>
</form>
<p>No modo LoRa o Wi-Fi é desligado. Para voltar, segure o botão central do
joystick por 3 segundos ou envie <code>wifi</code> pela serial USB.</p>
<p><a href="/status">Ver estado do dispositivo</a> · <a href="/resources">Memória e diagnóstico</a></p>
<form method="post" action="/restart">
<button type="submit">Reiniciar ESP32</button>
</form>
</body></html>)HTML";
  server.send(200, "text/html; charset=utf-8", page);
}

void receberConfiguracoes() {
  String newName = server.arg("device_name");
  newName.trim();
  if (!nomeValido(newName)) {
    server.send(400, "text/plain; charset=utf-8",
                "Informe um nome de 1 a 32 caracteres, sem caracteres de controle.");
    return;
  }
  uint64_t newId;
  if (!lerId(server.arg("establishment_id"), newId)) {
    server.send(400, "text/plain; charset=utf-8",
                "Informe um ID inteiro entre 1 e 9223372036854775807, usando somente dígitos.");
    return;
  }
  String newPlace = server.arg("establishment_name");
  String newUrl = server.arg("qr_url");
  newPlace.trim();
  newUrl.trim();
  if ((!newPlace.isEmpty() && !nomeValido(newPlace)) || !urlValida(newUrl)) {
    server.send(400, "text/plain; charset=utf-8", "Informe um nome válido e um link público HTTPS do Telegram de até 60 bytes.");
    return;
  }
  bool allowRadio = server.arg("radio_enabled") == "1";
  String saved = String(newId) + "\n" + newName + "\n" + newPlace + "\n" + newUrl + "\n" + (allowRadio ? "1" : "0");
  if (!nvsAvailable || preferences.putString("config", saved) != saved.length()) {
    Serial.println("Falha ao salvar configuracoes na NVS.");
    server.send(500, "text/plain; charset=utf-8", "Falha ao salvar configurações na NVS.");
    return;
  }
  if (newId != establishmentId) queueSession = {};
  deviceName = newName;
  establishmentId = newId;
  establishmentName = newPlace;
  qrUrl = newUrl;
  radioEnabled = allowRadio;
  configSaved = true;
  Serial.println("Configuracoes salvas na NVS.");
  Serial.print("Dispositivo salvo: ");
  Serial.println(deviceName);
  Serial.print("Estabelecimento salvo: ");
  Serial.println(establishmentId);
  server.sendHeader("Location", "/");
  server.send(303, "text/plain; charset=utf-8", "Configurações salvas.");
}

void receberWifi() {
  String ssid = server.arg("ssid");
  String password = server.arg("password");
  if (ssid.isEmpty() || ssid.length() > 32 || ssid.indexOf('\n') >= 0 ||
      ssid.indexOf('\r') >= 0 || strlen(ssid.c_str()) != ssid.length()) {
    server.send(400, "text/plain; charset=utf-8", "Informe um SSID de 1 a 32 bytes.");
    return;
  }
  if (!password.isEmpty() && (password.length() < 8 || password.length() > 63)) {
    server.send(400, "text/plain; charset=utf-8",
                "A senha deve ter de 8 a 63 caracteres, ou ficar vazia para rede aberta.");
    return;
  }
  if (password.indexOf('\n') >= 0 || password.indexOf('\r') >= 0 ||
      strlen(password.c_str()) != password.length()) {
    server.send(400, "text/plain; charset=utf-8", "Senha com caracteres inválidos.");
    return;
  }
  String entry = ssid + "\n" + password;
  bool saved = nvsAvailable && preferences.putString("wifi", entry) == entry.length();
  if (!saved) {
    server.send(500, "text/plain; charset=utf-8", "Falha ao salvar a rede na NVS.");
    return;
  }
  wifiSsid = ssid;
  wifiPassword = password;
  Serial.printf("Rede salva na NVS: \"%s\". Reconectando...\n", wifiSsid.c_str());
  server.sendHeader("Location", "/");
  server.send(303, "text/plain; charset=utf-8", "Rede salva. Conectando...");
  // Mantem o SoftAP aberto para o navegador nao perder a pagina.
  if (!apActive) abrirSoftAp();
  mode = DeviceMode::WIFI_CONFIG;
  WiFi.disconnect();
  conectarWiFi();
}

void ativarLora() {
  if (!configSaved || !radioEnabled) {
    server.send(409, "text/plain; charset=utf-8",
                "Salve a configuração e habilite o LoRaWAN após verificar o perfil de rádio.");
    return;
  }
  server.send(200, "text/plain; charset=utf-8",
              "Modo LoRa ativado. O Wi-Fi será desligado; acompanhe a fila no e-paper.\n"
              "Para voltar: segure o botão central por 3 s.");
  loraRequested = true;
  loraRequestedAt = millis();
  Serial.println("Modo LoRa solicitado pela pagina.");
}

void mostrarStatus() {
  String status = "Wi-Fi: ";
  status += WiFi.status() == WL_CONNECTED ? "conectado" : "desconectado";
  status += "\nDispositivo: " + deviceName;
  status += "\nEstabelecimento: " + String(establishmentId) + "\n";
  status += "Modo: " + String(modeText(mode)) + "\n";
  status += "Configuracao: " + String(configSaved ? "completa" : "pendente") + "\n";
  status += "Rede: " + (temRede() ? redeAtual() : String("-")) + "\n";
  status += "IP: " + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("-")) + "\n";
  status += "SoftAP: " + (apActive ? apSsid + " " + WiFi.softAPIP().toString() : String("desligado")) + "\n";
  status += "LoRa: " + String(modem.phaseText()) + "\n";
  status += "DevEUI: " + String(modem.hasDevEui() ? modem.devEui() : "-") + "\n";
  // Permite conferir o reset real sem alterar o texto da pagina.
  server.sendHeader("X-Uptime-Ms", String(millis()));
  server.send(200, "text/plain; charset=utf-8", status);
}

void reiniciarDispositivo() {
  server.send(200, "text/plain; charset=utf-8",
              "Reinicialização solicitada. Aguarde a reconexão do Wi-Fi e abra /status novamente.");
  restartRequested = true;
  restartRequestedAt = millis();
  Serial.println("Reinicio por software solicitado; configuracoes NVS preservadas.");
}

// ---------------------------------------------------------------- Entrada

void voltarParaConfiguracao(const char *origem) {
  Serial.printf("Retorno a configuracao solicitado (%s).\n", origem);
  errorRetryMs = 60000;
  entrarWifi();
}

void lerBotao() {
  bool pressed = digitalRead(kPinBotaoCentral) == LOW;
  unsigned long now = millis();
  if (pressed != botaoPressionado) {
    botaoPressionado = pressed;
    botaoDesde = now;
    botaoLongoTratado = false;
    return;
  }
  if (pressed && !botaoLongoTratado && now - botaoDesde >= kLongPressMs) {
    botaoLongoTratado = true;
    if (mode == DeviceMode::LORA_OPERATION || mode == DeviceMode::ERROR) {
      voltarParaConfiguracao("botao central");
    }
  }
}

void imprimirEstado() {
  Serial.printf("Modo: %s | Dispositivo: %s | Estabelecimento: %llu | Config: %s\n",
                modeText(mode), deviceName.c_str(),
                static_cast<unsigned long long>(establishmentId),
                configSaved ? "completa" : "pendente");
  Serial.printf("Wi-Fi: %s | IP: %s | SoftAP: %s\n",
                WiFi.status() == WL_CONNECTED ? "conectado" : "desconectado",
                WiFi.localIP().toString().c_str(), apActive ? apSsid.c_str() : "desligado");
  Serial.printf("LoRa: %s | DevEUI: %s\n", modem.phaseText(),
                modem.hasDevEui() ? modem.devEui() : "-");
  const auto &snapshot = queueSession.latest();
  static constexpr const char *screens[] = {"sincronizando", "disponível", "fila", "chamada",
                                             "cancelado", "desatualizado", "indisponível"};
  if (mode == DeviceMode::LORA_OPERATION) {
    uint32_t now = millis();
    Serial.printf("Tela: %s | alerta_ms=%lu\n", screens[unsigned(queueSession.screen(now))],
                  static_cast<unsigned long>(queueSession.alertRemaining(now)));
  }
  if (snapshot.serverEpoch) {
    Serial.printf("Fila: entrada %llu, posição %u, %s\n",
                  static_cast<unsigned long long>(snapshot.entryId), snapshot.position,
                  pager::statusText(snapshot.status));
  } else Serial.println("Fila: sem dados");
}

void testeSerial(const String &command) {
#ifdef PAGER_WOKWI_SIMULATION
  if ((diagnostics || simulatedRadio) && command == "diag sync") {
    if (!simulatedRadio) {
      simulatedRadio = true;
      entrarLora();
    }
    simulatedLink = true;
    queueSession.challenge(1, millis());
    Serial.println("[Wokwi] nonce 1, janela 45 s. RX usa sessão e saídas reais do firmware.");
    return;
  }
  if (simulatedRadio) {
    if (command == "diag off") voltarParaConfiguracao("diagnóstico Wokwi");
    else if (command == "diag link off") {
      simulatedLink = false;
      queueSession.disconnect();
      atualizarSaidas(millis());
      Serial.println("[Wokwi] enlace interrompido. Use diag sync para restabelecer.");
    } else if (command.startsWith("RX:")) {
      pager::RxFrame frame;
      if (pager::parseRxLine(command.c_str(), frame)) tratarDownlink(frame);
      else Serial.println("[Wokwi] linha RX inválida.");
    }
    return;
  }
#endif
#ifdef PAGER_WOKWI_SIMULATION
  bool diagnosticAuthorized = true;  // simulação local não tem saídas reais
#else
  bool diagnosticAuthorized = digitalRead(kPinBotaoCentral) == LOW;
#endif
  if (command == "diag on" && diagnosticAuthorized &&
      (mode == DeviceMode::WIFI_CONFIG || mode == DeviceMode::WIFI_CONNECTED)) {
    diagnostics = true;
    diagnosticAt = millis();
    Serial.println("[Diag] habilitado por 120 s. Comandos: display, botao, motor, led, uart, sync, RX:<...>, tela 0..6.");
    return;
  }
  if (!diagnostics) {
    Serial.println("[Diag] na configuração, mantenha o botão central pressionado e envie diag on.");
    return;
  }
  if (command == "diag off") {
    diagnostics = diagnosticScreen = displayTest = false;
    outputs::set(outputs::Mode::Off);
  } else if (command == "diag display") {
    displayTest = true;
    tela::showError("Teste do display", "Confira texto e contraste", "Diagnóstico");
    Serial.println("[Diag] atualização enfileirada. Confira tempo/BUSY no log da tela.");
  } else if (command == "diag botao") {
    Serial.printf("[Diag] botão: %s\n", digitalRead(kPinBotaoCentral) == LOW ? "pressionado" : "solto");
  } else if (command == "diag motor") {
    if (kMotorEnabled) outputs::set(outputs::Mode::MotorTest, 1000);
    else Serial.println("[Diag] motor desabilitado no perfil físico.");
  }
  else if (command == "diag led") outputs::set(outputs::Mode::LedTest, 1000);
  else if (command == "diag uart") modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink, false);
  else if (command == "diag sync") {
    testSession = {};
    testSession.challenge(1, millis());
    Serial.printf("[Diag] nonce 1, epoch atual %lu; janela 45 s para RX.\n",
                  static_cast<unsigned long>(time(nullptr)));
  } else if (command.startsWith("RX:")) {
    pager::Snapshot snapshot;
    pager::RxFrame frame;
    if (pager::parseRxLine(command.c_str(), frame) &&
        pager::decodeSnapshot(frame, establishmentId, snapshot) == pager::DecodeResult::Ok &&
        testSession.accept(snapshot, millis())) {
      displayTest = false;
      testScreen = testSession.screen(millis());
      diagnosticScreen = true;
      Serial.println("[Diag] snapshot aceito; saídas operacionais desativadas.");
    } else Serial.println("[Diag] snapshot rejeitado.");
  } else if (command.startsWith("diag tela ") && command.length() == 11 &&
             command[10] >= '0' && command[10] <= '6') {
    testSession = {};
    displayTest = false;
    testScreen = pager::Screen(command[10] - '0');
    diagnosticScreen = true;
  } else Serial.println("[Diag] comando desconhecido.");
}

void lerSerial() {
  for (unsigned bytes = 0; bytes < 192 && Serial.available(); ++bytes) {
    auto line = serialLine.feed(char(Serial.read()));
    if (line != LineResult::Ready) continue;
    String command = serialLine.data();
    command.trim();
    if (command.isEmpty()) continue;
    if (command == "status") imprimirEstado();
    else if (command == "mem") imprimirRecursos();
    else if (command == "mem on" || command == "mem off") {
      memoryTrace = command == "mem on";
      lastMemorySample = millis();
      if (memoryTrace) imprimirRecursos();
    }
    else if (command == "provision ap" && apActive && digitalRead(kPinBotaoCentral) == LOW) {
      Serial.printf("Provisionamento físico do SoftAP %s: %s\n", apSsid.c_str(), apPassword.c_str());
    }
    else if (command == "wifi") voltarParaConfiguracao("serial");
    else if (command == "lora") {
      if (configSaved && radioEnabled) entrarLora();
      else Serial.println("Salve a configuração e habilite o rádio no formulário.");
    } else if (command == "limpar" && mode != DeviceMode::LORA_OPERATION) {
      queueSession = {};
      if (nvsAvailable && preferences.isKey("queue")) preferences.remove("queue");
      Serial.println("Cache antigo da fila removido.");
    } else if (command.startsWith("diag ") || command.startsWith("RX:")) testeSerial(command);
    else Serial.println("Comandos: status | mem | wifi | lora | diag on");
  }
}

// ---------------------------------------------------------------- Ciclo

void processarWifi(unsigned long now) {
  bool connected = WiFi.status() == WL_CONNECTED;
  if (mode == DeviceMode::WIFI_CONFIG) {
    if (connected) {
      mode = DeviceMode::WIFI_CONNECTED;
      connectedAt = now;
      staLostAt = 0;
      Serial.printf("Wi-Fi conectado. IP: %s  Acesse: http://%s/\n",
                    WiFi.localIP().toString().c_str(), WiFi.localIP().toString().c_str());
      // Horario de Brasilia para "ultima atualizacao" no e-paper.
      configTzTime("<-03>3", "pool.ntp.org", "a.ntp.br");
    } else if (!apActive && now - staStartedAt >= kStaTimeoutMs) {
      Serial.printf("Wi-Fi: sem conexao em %lu s (status %d). Abrindo SoftAP; "
                    "novas tentativas continuam.\n", kStaTimeoutMs / 1000,
                    static_cast<int>(WiFi.status()));
      abrirSoftAp();
    }
    return;
  }
  // WIFI_CONNECTED
  if (!connected) {
    if (!staLostAt) {
      staLostAt = now;
      Serial.println("Wi-Fi desconectado; tentando reconectar.");
    } else if (now - staLostAt >= kStaLostMs) {
      mode = DeviceMode::WIFI_CONFIG;
      staStartedAt = now;
      abrirSoftAp();
    }
    return;
  }
  if (staLostAt) {
    staLostAt = 0;
    Serial.printf("Wi-Fi reconectado. IP: %s\n", WiFi.localIP().toString().c_str());
  }
  if (apActive && now - connectedAt >= kApGraceMs) fecharSoftAp();
}

void processarLora(unsigned long now) {
  queueSession.tick(now);
#ifdef PAGER_WOKWI_SIMULATION
  if (simulatedRadio) {
    atualizarSaidas(now);
    return;
  }
#endif
  if (modem.phase() == LoraModem::Phase::NoModem) {
    entrarErro("Modem LoRa ausente", "Sem resposta em GPIO47/48 (9600 baud)",
               DeviceMode::LORA_OPERATION);
    return;
  }
  if (modem.phase() != LoraModem::Phase::Joined) {
    if (wasJoined) {
      wasJoined = false;
      helloSent = false;
      syncAttempts = 0;
      queueSession.disconnect();
    }
    atualizarSaidas(now);
    return;
  }
  errorRetryMs = 60000;
  if (!helloSent) {
    enviarPresenca(joinedBefore ? 2 : 0);
    if (helloSent && joinedBefore) ++reconnects;
    if (helloSent) joinedBefore = true;
  } else if (!queueSession.synchronized() && syncAttempts < 3 &&
             now - lastHelloAt >= (syncAttempts == 1 ? 60000UL : 120000UL)) {
    enviarPresenca(2);
  } else if (now - lastHelloAt >= kHeartbeatMs) {
    syncAttempts = 0;
    enviarPresenca(1);
  }
  wasJoined = true;
  atualizarSaidas(millis());
}

void processarErro(unsigned long now) {
  if (now - errorAt < errorRetryMs) return;
  // Nova tentativa sem reiniciar a placa; espera cresce ate 10 min.
  errorRetryMs = min(errorRetryMs * 2, 600000UL);
  Serial.println("[ERRO] nova tentativa de recuperacao.");
  if (errorReturnMode == DeviceMode::LORA_OPERATION) {
    mode = DeviceMode::LORA_OPERATION;
    helloSent = false;
    modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink, radioEnabled);
  } else {
    entrarWifi();
  }
}

bool falhaRepetida() {
  esp_reset_reason_t reason = esp_reset_reason();
  bool crash = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT ||
               reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT ||
               reason == ESP_RST_BROWNOUT;
  if (crashMagic != 0x50414745) {  // "PAGE"
    crashMagic = 0x50414745;
    crashCount = 0;
  }
  crashCount = crash ? crashCount + 1 : 0;
  if (crash) Serial.printf("Reinicio por falha (motivo %d), %lu seguido(s).\n",
                           static_cast<int>(reason), static_cast<unsigned long>(crashCount));
  return crashCount >= kCrashLimit;
}

void setup() {
  outputs::prepareMotor();
  Serial.begin(115200);
  unsigned long started = millis();
  while (!Serial && millis() - started < 2000) delay(10);
  Serial.println("\nIoT Pager - servidor de configuracoes");
  // Fuso de Brasilia desde o boot: horarios salvos na NVS aparecem certos
  // mesmo no modo LoRa, quando nao ha NTP.
  setenv("TZ", "<-03>3", 1);
  tzset();
  pinMode(kPinBotaoCentral, INPUT_PULLUP);
  outputs::begin();
  carregarConfiguracoes();
  carregarEstadoExtra();
  Serial.print("Dispositivo carregado: ");
  Serial.println(deviceName);
  Serial.print("Estabelecimento carregado: ");
  Serial.println(establishmentId);
  tela::begin();

  server.on("/", HTTP_GET, mostrarPagina);
  server.on("/config", HTTP_POST, receberConfiguracoes);
  server.on("/status", HTTP_GET, mostrarStatus);
  server.on("/resources", HTTP_GET, mostrarRecursos);
  server.on("/restart", HTTP_POST, reiniciarDispositivo);
  server.on("/wifi", HTTP_POST, receberWifi);
  server.on("/mode/lora", HTTP_POST, ativarLora);

  delay(20);
  bool forcarConfig = digitalRead(kPinBotaoCentral) == LOW;
  bool modoLoraSalvo = nvsAvailable && preferences.getUChar("mode", 0) == 1;
  if (falhaRepetida()) {
    Serial.println("Falhas seguidas no boot: entrando na configuracao.");
    forcarConfig = true;
  }
  if (forcarConfig) Serial.println("Botao central/falhas: modo de configuracao forcado.");
  if (modoLoraSalvo && !configSaved) {
    Serial.println("Modo LoRa salvo, mas a configuracao esta incompleta.");
  }
  if (modoLoraSalvo && configSaved && radioEnabled && !forcarConfig) {
    entrarLora();
  } else {
    entrarWifi();
  }
  imprimirRecursos();
}

void loop() {
  if (serverStarted) server.handleClient();
  modem.loop();
  lerBotao();
  lerSerial();
  // Lido depois das entradas: elas podem trocar de modo e marcar instantes
  // com millis(); um "now" anterior faria a subtracao sem sinal estourar.
  unsigned long now = millis();

  switch (mode) {
    case DeviceMode::WIFI_CONFIG:
    case DeviceMode::WIFI_CONNECTED:
      processarWifi(now);
      break;
    case DeviceMode::LORA_OPERATION:
      processarLora(now);
      break;
    case DeviceMode::ERROR:
      processarErro(now);
      break;
  }

  // Transicao pedida pela pagina: espera a resposta HTTP sair.
  if (loraRequested && millis() - loraRequestedAt >= 1000) {
    loraRequested = false;
    entrarLora();
  }
  // Aguarda a resposta HTTP sair antes de reiniciar o microcontrolador.
  if (restartRequested && millis() - restartRequestedAt >= 1000) {
    Serial.println("Executando ESP.restart()...");
    restartRequested = false;
    outputs::set(outputs::Mode::Off);
    ESP.restart();
  }
  if (!crashCountCleared && now >= kStableUptimeMs) {
    crashCount = 0;
    crashCountCleared = true;
  }
  if (memoryTrace && now - lastMemorySample >= 60000) {
    lastMemorySample = now;
    imprimirRecursos();
  }
  if (diagnostics && now - diagnosticAt >= 120000) {
    diagnostics = diagnosticScreen = displayTest = false;
    outputs::set(outputs::Mode::Off);
  }
  // Mailbox de 1 posição. O painel nunca executa no loop de rádio e HTTP.
  static unsigned long lastScreenAt = 0;
  if (now - lastScreenAt >= 1000) {
    lastScreenAt = now;
    atualizarTela();
  }
  delay(2);
}
