#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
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

WebServer server(80);
Preferences preferences;
LoraModem modem;

String deviceName = "ESP32-01";
String establishmentName, qrUrl;
uint64_t establishmentId = 1;
bool nvsAvailable = false;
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

String serialLine;

bool lerId(const String &text, uint64_t &value) {
  if (text.isEmpty()) return false;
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
  if (!url.startsWith("https://") || url.length() <= 8 || url.length() > 60) return false;
  if (!isalnum(static_cast<unsigned char>(url[8]))) return false;
  for (size_t i = 8; i < url.length(); i++) {
    if (url[i] < 33 || url[i] > 126 || url[i] == '@') return false;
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
  String saved = preferences.getString("config", "");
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
    String url = saved.substring(placeEnd + 1);
    if (nomeValido(place)) establishmentName = place;
    if (urlValida(url)) qrUrl = url;
  }
  configSaved = true;
  Serial.println("Configuracoes recuperadas da NVS.");
}

void carregarEstadoExtra() {
  if (nvsAvailable) {
    wifiSsid = preferences.getString("wifi_ssid", "");
    wifiPassword = preferences.getString("wifi_pass", "");
    apPassword = preferences.getString("ap_pass", "");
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
void tratarDownlink(const char *line);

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
  Serial.printf("SoftAP \"%s\" ativo. Senha: %s  Acesse: http://%s/\n",
                apSsid.c_str(), apPassword.c_str(),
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
  outputs::set(outputs::Mode::Off);
  diagnosticScreen = false;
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
  // O modem tambem roda no modo Wi-Fi: mostra o DevEUI na pagina e ja
  // conecta na rede LoRaWAN antes da troca de modo.
  modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink);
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

bool lerSnapshot(const char *line, pager::Snapshot &snapshot) {
  pager::RxFrame frame;
  if (!pager::parseRxLine(line, frame)) {
    Serial.println("[Fila] linha RX mal formada.");
    return false;
  }
  auto result = pager::decodeSnapshot(frame, establishmentId, snapshot);
  if (result != pager::DecodeResult::Ok) {
    Serial.printf("[Fila] mensagem rejeitada: %s.\n", pager::decodeResultText(result));
  }
  return result == pager::DecodeResult::Ok;
}

void atualizarSaidas(unsigned long now) {
  if (mode != DeviceMode::LORA_OPERATION) return;
  using outputs::Mode;
  if (modem.phase() != LoraModem::Phase::Joined) outputs::set(Mode::Off);
  else if (queueSession.screen(now) == pager::Screen::Called) {
    outputs::set(Mode::Called, queueSession.alertRemaining(now));
  } else if (queueSession.screen(now) == pager::Screen::Waiting) {
    outputs::set(Mode::Waiting, 5000);
  } else outputs::set(Mode::Off);
}

void tratarDownlink(const char *line) {
  if (mode != DeviceMode::LORA_OPERATION || modem.phase() != LoraModem::Phase::Joined) return;
  pager::Snapshot snapshot;
  if (!lerSnapshot(line, snapshot)) return;
  unsigned long now = millis();
  if (!queueSession.accept(snapshot, now, horaValida() ? uint32_t(time(nullptr)) : 0)) {
    Serial.println("[Fila] mensagem fora da sessão, duplicada ou antiga.");
    return;
  }
  syncAttempts = 0;
  atualizarSaidas(now);
  Serial.printf("[Fila] entrada %llu: posição %u, %s.\n",
                static_cast<unsigned long long>(snapshot.entryId), snapshot.position,
                pager::statusText(snapshot.status));
}

void entrarLora() {
  outputs::set(outputs::Mode::Off);
  diagnostics = diagnosticScreen = false;
  queueSession = {};
  wasJoined = joinedBefore = false;
  syncAttempts = 0;
  server.stop();
  serverStarted = false;
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  apActive = false;
  mode = DeviceMode::LORA_OPERATION;
  salvarModo(true);
  helloSent = false;
  // Se o modem ja foi iniciado no modo Wi-Fi, mantem a sessao em andamento.
  if (modem.phase() == LoraModem::Phase::Off ||
      modem.phase() == LoraModem::Phase::NoModem) {
    modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink);
  }
  Serial.printf("Modo: %s (Wi-Fi desligado)\n", modeText(mode));
}

void enviarPresenca(uint8_t reason) {
  uint32_t nonce = esp_random();
  if (nonce == 0) nonce = 1;
  char hex[2 * pager::kPresenceSize + 1];
  pager::encodePresenceHex(establishmentId, nonce, reason, hex);
  if (modem.sendHex(pager::kUplinkPort, hex)) {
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
  info.remainingMinutes = (session.alertRemaining(now) + 59999) / 60000;
  return info;
}

String textoEnlace() {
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
  if (diagnosticScreen) {
    auto info = dadosTela(testSession, testScreen, now);
    info.link = "DIAGNÓSTICO";
    if (!testSession.latest().serverEpoch) {
      info.position = 2;
      info.groups = 6;
      info.waitMinutes = 8;
      info.servedAt = "12:00";
      info.remainingMinutes = 4;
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
<p><label>Link oficial para QR Code (HTTPS, opcional):<br>
<input name="qr_url" type="url" maxlength="60" value=")HTML";
  page += escaparHtml(qrUrl);
  page += R"HTML("></label></p>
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
<p><a href="/status">Ver estado do dispositivo</a></p>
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
    server.send(400, "text/plain; charset=utf-8", "Informe um nome válido e um link HTTPS de até 60 bytes.");
    return;
  }
  String saved = String(newId) + "\n" + newName + "\n" + newPlace + "\n" + newUrl;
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
  if (ssid.isEmpty() || ssid.length() > 32) {
    server.send(400, "text/plain; charset=utf-8", "Informe um SSID de 1 a 32 bytes.");
    return;
  }
  if (!password.isEmpty() && (password.length() < 8 || password.length() > 63)) {
    server.send(400, "text/plain; charset=utf-8",
                "A senha deve ter de 8 a 63 caracteres, ou ficar vazia para rede aberta.");
    return;
  }
  bool saved = nvsAvailable && preferences.putString("wifi_ssid", ssid) == ssid.length();
  if (saved && password.length()) {
    saved = preferences.putString("wifi_pass", password) == password.length();
  } else if (saved && preferences.isKey("wifi_pass")) {
    saved = preferences.remove("wifi_pass");  // rede aberta
  }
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
  if (!configSaved) {
    server.send(409, "text/plain; charset=utf-8",
                "Salve o nome do dispositivo e o ID do estabelecimento antes de ativar o LoRa.");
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
  if (snapshot.serverEpoch) {
    Serial.printf("Fila: entrada %llu, posição %u, %s\n",
                  static_cast<unsigned long long>(snapshot.entryId), snapshot.position,
                  pager::statusText(snapshot.status));
  } else Serial.println("Fila: sem dados");
}

void testeSerial(const String &command) {
  if (command == "diag on" && digitalRead(kPinBotaoCentral) == LOW &&
      (mode == DeviceMode::WIFI_CONFIG || mode == DeviceMode::WIFI_CONNECTED)) {
    diagnostics = true;
    diagnosticAt = millis();
    Serial.println("[Diag] habilitado por 120 s. Comandos: display, botao, motor, led, uart, sync, RX:<...>, tela 0..5.");
    return;
  }
  if (!diagnostics) {
    Serial.println("[Diag] na configuração, mantenha o botão central pressionado e envie diag on.");
    return;
  }
  if (command == "diag off") {
    diagnostics = diagnosticScreen = false;
    outputs::set(outputs::Mode::Off);
  } else if (command == "diag display") {
    tela::showError("Teste do display", "Confira texto e contraste", " Diagnóstico");
    Serial.printf("[Diag] BUSY observado: %s\n", tela::present() ? "sim" : "não");
  } else if (command == "diag botao") {
    Serial.printf("[Diag] botão: %s\n", digitalRead(kPinBotaoCentral) == LOW ? "pressionado" : "solto");
  } else if (command == "diag motor") outputs::set(outputs::Mode::MotorTest, 1000);
  else if (command == "diag led") outputs::set(outputs::Mode::LedTest, 1000);
  else if (command == "diag uart") modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink);
  else if (command == "diag sync") {
    testSession = {};
    testSession.challenge(1, millis());
    Serial.printf("[Diag] nonce 1, epoch atual %lu; janela 45 s para RX.\n",
                  static_cast<unsigned long>(time(nullptr)));
  } else if (command.startsWith("RX:")) {
    pager::Snapshot snapshot;
    if (lerSnapshot(command.c_str(), snapshot) && testSession.accept(snapshot, millis())) {
      testScreen = testSession.screen(millis());
      diagnosticScreen = true;
      Serial.println("[Diag] snapshot aceito; saídas operacionais desativadas.");
    } else Serial.println("[Diag] snapshot rejeitado.");
  } else if (command.startsWith("diag tela ") && command.length() == 11 &&
             command[10] >= '0' && command[10] <= '5') {
    testSession = {};
    testScreen = pager::Screen(command[10] - '0');
    diagnosticScreen = true;
  } else Serial.println("[Diag] comando desconhecido.");
}

void lerSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\n' && c != '\r') {
      if (serialLine.length() < 160) serialLine += c;
      continue;
    }
    String command = serialLine;
    serialLine = "";
    command.trim();
    if (command.isEmpty()) continue;
    if (command == "status") imprimirEstado();
    else if (command == "wifi") voltarParaConfiguracao("serial");
    else if (command == "lora") {
      if (configSaved) entrarLora();
      else Serial.println("Configuração pendente: salve nome e estabelecimento antes.");
    } else if (command == "limpar" && mode != DeviceMode::LORA_OPERATION) {
      queueSession = {};
      if (nvsAvailable && preferences.isKey("queue")) preferences.remove("queue");
      Serial.println("Cache antigo da fila removido.");
    } else if (command.startsWith("diag ") || command.startsWith("RX:")) testeSerial(command);
    else Serial.println("Comandos: status | wifi | lora | diag on");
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
    modem.begin(Serial1, kPinLoraRx, kPinLoraTx, tratarDownlink);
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
  pinMode(kPinMotor, OUTPUT);
  digitalWrite(kPinMotor, LOW);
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
  if (modoLoraSalvo && configSaved && !forcarConfig) {
    entrarLora();
  } else {
    entrarWifi();
  }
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
  if (diagnostics && now - diagnosticAt >= 120000) {
    diagnostics = diagnosticScreen = false;
    outputs::set(outputs::Mode::Off);
  }
  // Monta o conteudo 4x por segundo; a tela so redesenha se ele mudar.
  static unsigned long lastScreenAt = 0;
  if (now - lastScreenAt >= 250) {
    lastScreenAt = now;
    atualizarTela();
  }
  delay(2);
}
