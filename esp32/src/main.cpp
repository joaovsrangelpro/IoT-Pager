#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <stdint.h>

WebServer server(80);
Preferences preferences;

String deviceName = "ESP32-01";
uint32_t establishmentId = 1;
bool nvsAvailable = false;
bool restartRequested = false;
unsigned long restartRequestedAt = 0;

bool lerId(const String &text, uint32_t &value) {
  if (text.isEmpty()) return false;
  uint32_t number = 0;
  for (size_t i = 0; i < text.length(); i++) {
    if (text[i] < '0' || text[i] > '9') return false;
    uint32_t digit = text[i] - '0';
    if (number > (UINT32_MAX - digit) / 10) return false;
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
  uint32_t savedId;
  String savedName = saved.substring(separator + 1);
  if (separator < 1 || !lerId(saved.substring(0, separator), savedId) ||
      !nomeValido(savedName)) {
    Serial.println("Configuracao NVS invalida; usando valores padrao.");
    return;
  }
  deviceName = savedName;
  establishmentId = savedId;
  Serial.println("Configuracoes recuperadas da NVS.");
}

void conectarWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin("Wokwi-GUEST", "", 6);
  Serial.print("Conectando ao Wi-Fi");
  unsigned long started = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - started < 20000) {
    delay(250);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(" conectado.");
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(" timeout. Verifique a rede simulada e o gateway.");
  }
}

void mostrarPagina() {
  String page = R"HTML(<!doctype html>
<html lang="pt-BR">
<head><meta charset="utf-8"><title>IoT Pager - Configurações</title></head>
<body>
<h1>IoT Pager - Configurações</h1>
<form method="post" action="/config">
<p><label>Nome do dispositivo:<br>
<input name="device_name" maxlength="32" required value=")HTML";
  page += escaparHtml(deviceName);
  page += R"HTML("></label></p>
<p><label>ID do estabelecimento:<br>
<input name="establishment_id" type="number" min="1" max="4294967295" step="1" required value=")HTML";
  page += String(establishmentId);
  page += R"HTML("></label></p>
<button type="submit">Salvar configurações</button>
</form>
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
  uint32_t newId;
  if (!lerId(server.arg("establishment_id"), newId)) {
    server.send(400, "text/plain; charset=utf-8",
                "Informe um ID inteiro entre 1 e 4294967295, usando somente dígitos.");
    return;
  }
  // Uma chave guarda os dois campos juntos, evitando uma gravacao pela metade.
  String saved = String(newId) + "\n" + newName;
  if (!nvsAvailable || preferences.putString("config", saved) != saved.length()) {
    Serial.println("Falha ao salvar configuracoes na NVS.");
    server.send(500, "text/plain; charset=utf-8", "Falha ao salvar configurações na NVS.");
    return;
  }
  deviceName = newName;
  establishmentId = newId;
  Serial.println("Configuracoes salvas na NVS.");
  Serial.print("Dispositivo salvo: ");
  Serial.println(deviceName);
  Serial.print("Estabelecimento salvo: ");
  Serial.println(establishmentId);
  server.sendHeader("Location", "/");
  server.send(303, "text/plain; charset=utf-8", "Configurações salvas.");
}

void mostrarStatus() {
  String status = "Wi-Fi: ";
  status += WiFi.status() == WL_CONNECTED ? "conectado" : "desconectado";
  status += "\nDispositivo: " + deviceName;
  status += "\nEstabelecimento: " + String(establishmentId) + "\n";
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

void setup() {
  Serial.begin(115200);
  unsigned long started = millis();
  while (!Serial && millis() - started < 2000) delay(10);
  Serial.println("\nIoT Pager - servidor de configuracoes");
  carregarConfiguracoes();
  Serial.print("Dispositivo carregado: ");
  Serial.println(deviceName);
  Serial.print("Estabelecimento carregado: ");
  Serial.println(establishmentId);
  conectarWiFi();
  server.on("/", HTTP_GET, mostrarPagina);
  server.on("/config", HTTP_POST, receberConfiguracoes);
  server.on("/status", HTTP_GET, mostrarStatus);
  server.on("/restart", HTTP_POST, reiniciarDispositivo);
  server.begin();
  Serial.println("HTTP na porta 80. No Mac: http://localhost:8180");
}

void loop() {
  server.handleClient();
  // Aguarda a resposta HTTP sair antes de reiniciar o microcontrolador.
  if (restartRequested && millis() - restartRequestedAt >= 1000) {
    Serial.println("Executando ESP.restart()...");
    restartRequested = false;
    ESP.restart();
  }
  delay(2);
}
