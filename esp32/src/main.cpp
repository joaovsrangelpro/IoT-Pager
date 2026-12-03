#include <Arduino.h>
#include <GxEPD2_BW.h>
#include <U8g2_for_Adafruit_GFX.h>
#include <QRCodeGFX.h>
#include <Adafruit_NeoPixel.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <stdint.h>

// Credenciais do Wi-Fi em include/wifi_secrets.h (fora do Git)
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#else
#warning "include/wifi_secrets.h ausente: o Wi-Fi nao sera conectado."
#endif


U8G2_FOR_ADAFRUIT_GFX fontes;
GxEPD2_290_T94_V2 modeloTela(10, 14, 15, 16);
GxEPD2_BW<GxEPD2_290_T94_V2, GxEPD2_290_T94_V2::HEIGHT> tela(modeloTela);
QRCodeGFX qrcode(tela);
WebServer server(80);
Preferences preferences;

const int PINO_MOTOR = 4;
const bool TESTE_MOTOR = false; // true: motor sempre ligado (teste); false: funcionamento normal

// --- Fita de LED e motor (adaptado do codigo do Eric) ---
const int PINO_LED = 9;
const int NUM_LEDS = 28;
Adafruit_NeoPixel strip(NUM_LEDS, PINO_LED, NEO_GRB + NEO_KHZ800);

enum ESTADO
{
  DESLIGADO,   // fora da fila: fita apagada, motor parado
  HIBERNANDO,  // na fila: piscada verde a cada 10 s
  ESPERANDO,   // chegou a vez: pausa de 2 s entre os alertas
  ALERTA,      // chegou a vez: acende os LEDs em vermelho um a um, motor ligado
  DESCANSO     // chegou a vez: apaga tudo e volta a esperar
};

ESTADO estado = DESLIGADO;
unsigned long instanteAnterior = 0;
int ledAtual = 0;

// Configuracoes (pagina web do ESP, gravadas na NVS)
String deviceName = "26";          // nome do pager, aparece na tela
String restaurante = "Ninja Sushi";
uint32_t establishmentId = 1;
bool nvsAvailable = false;
bool restartRequested = false;
unsigned long restartRequestedAt = 0;
int minutosPorPessoa = 4;

int posicao = 0;
int tamanhoFila = 0;
bool estaNaFila = false;
String horaLiberacao = "";

unsigned long segundosBase = 0;
unsigned long instanteBase = 0;
bool temHora = false;

String horaDesenhada = "";
unsigned long instanteUltimoUplink = 0;

bool conectando = false;
unsigned long instanteJoin = 0;


void ajustarRelogio(String horario)
{
  int primeiroDoisPontos = horario.indexOf(':');
  int segundoDoisPontos = horario.indexOf(':', primeiroDoisPontos + 1);

  int hora = horario.substring(0, primeiroDoisPontos).toInt();
  int minuto = 0;
  int segundo = 0;

  if (segundoDoisPontos > 0)
  {
    minuto = horario.substring(primeiroDoisPontos + 1, segundoDoisPontos).toInt();
    segundo = horario.substring(segundoDoisPontos + 1).toInt();
  }
  else
  {
    minuto = horario.substring(primeiroDoisPontos + 1).toInt();
  }

  segundosBase = hora * 3600 + minuto * 60 + segundo;
  instanteBase = millis();
  temHora = true;
}

String doisDigitos(int numero)
{
  if (numero < 10)
  {
    return "0" + String(numero);
  }
  return String(numero);
}

String horaAtual()
{
  if (!temHora)
  {
    return "--:--";
  }

  unsigned long passou = (millis() - instanteBase) / 1000;
  unsigned long agora = segundosBase + passou;

  int hora = (agora / 3600) % 24;
  int minuto = (agora / 60) % 60;

  return doisDigitos(hora) + ":" + doisDigitos(minuto);
}

void desenharCabecalho(String titulo)
{
  fontes.setFont(u8g2_font_helvB12_te);
  fontes.setFontMode(1);
  fontes.setCursor(6, 17);
  fontes.print(titulo);
  fontes.setCursor(251, 17);
  fontes.print(horaAtual());

  fontes.setFont(u8g2_font_open_iconic_all_2x_t);
  fontes.setFontMode(1);
  fontes.drawGlyph(227, 18, 123);

  tela.drawLine(0, 22, 295, 22, GxEPD_BLACK);
}

void desenharTelaSemFila()
{
  tela.fillScreen(GxEPD_WHITE);

  desenharCabecalho("PAGER");

  fontes.setFont(u8g2_font_helvB24_te);
  fontes.setFontMode(1);
  fontes.setCursor(131, 78);
  fontes.print(deviceName);

  fontes.setFont(u8g2_font_helvB12_te);
  fontes.setFontMode(1);
  fontes.setCursor(27, 119);
  fontes.print("Entre na fila de um restaurante");

  tela.display(true);
}

void desenharTelaNaFila()
{
  tela.fillScreen(GxEPD_WHITE);

  //maldito qr code tem que ser desenhado primeiro
  qrcode.setScale(3);
  qrcode.draw("https://t.me/Pager_iot_bot", 1, 19);

  desenharCabecalho("PAGER " + deviceName);

  fontes.setFont(u8g2_font_helvB10_te);
  fontes.setFontMode(1);
  fontes.setCursor(16, 120);
  fontes.print("Telegram");
  fontes.setCursor(104, 38);
  fontes.print("Restaurante");

  fontes.setFont(u8g2_font_helvB14_te);
  fontes.setFontMode(1);
  fontes.setCursor(104, 56);
  fontes.print(restaurante);

  fontes.setFont(u8g2_font_helvB18_te);
  fontes.setFontMode(1);
  fontes.setCursor(104, 84);
  fontes.print(String(posicao) + "º na fila");

  fontes.setFont(u8g2_font_helvB10_te);
  fontes.setFontMode(1);
  fontes.setCursor(104, 104);
  fontes.print("Espera: ~" + String(posicao * minutosPorPessoa) + " min");
  fontes.setCursor(104, 122);
  fontes.print("Fila: " + String(tamanhoFila) + " pessoas");

  tela.display(true);
}

void desenharTelaSuaVez()
{
  tela.fillScreen(GxEPD_WHITE);

  desenharCabecalho("PAGER " + deviceName);

  fontes.setFont(u8g2_font_helvB18_te);
  fontes.setFontMode(1);
  fontes.setCursor(52, 52);
  fontes.print("Chegou sua vez!");

  fontes.setFont(u8g2_font_helvB12_te);
  fontes.setFontMode(1);
  fontes.setCursor(47, 76);
  fontes.print("Chegue em até 5 minutos");
  fontes.setCursor(48, 94);
  fontes.print("para garantir sua entrada.");

  fontes.setFont(u8g2_font_helvB10_te);
  fontes.setFontMode(1);
  fontes.setCursor(53, 120);
  fontes.print("Entrada liberada às: " + horaLiberacao);

  tela.display(true);
}

void desenharTela()
{
  if (!estaNaFila)
  {
    desenharTelaSemFila();
  }
  else if (posicao <= 0)
  {
    desenharTelaSuaVez();
  }
  else
  {
    desenharTelaNaFila();
  }

  horaDesenhada = horaAtual();
}

void tratarDados(String dados)
{
  int primeiraVirgula = dados.indexOf(',');
  int segundaVirgula = dados.indexOf(',', primeiraVirgula + 1);

  if (primeiraVirgula < 0 || segundaVirgula < 0)
  {
    Serial.println("Formato invalido: " + dados);
    return;
  }

  int posicaoAntes = posicao;
  int tamanhoAntes = tamanhoFila;
  bool naFilaAntes = estaNaFila;

  posicao = dados.substring(0, primeiraVirgula).toInt();
  tamanhoFila = dados.substring(primeiraVirgula + 1, segundaVirgula).toInt();
  ajustarRelogio(dados.substring(segundaVirgula + 1));

  if (posicao < 0)
  {
    estaNaFila = false;   // fora da fila: tela inicial, motor e LED desligados
    horaLiberacao = "";
  }
  else if (posicao == 0)
  {
    estaNaFila = true;    // chegou a vez: guarda a hora da liberacao uma vez so
    if (horaLiberacao == "")
    {
      horaLiberacao = horaAtual();
    }
  }
  else
  {
    estaNaFila = true;    // ainda esperando
    horaLiberacao = "";
  }

  Serial.println("Fila: " + String(posicao) + "/" + String(tamanhoFila) +
                 " as " + horaAtual());
  if (posicao != posicaoAntes || tamanhoFila != tamanhoAntes || estaNaFila != naFilaAntes)
  {
    desenharTela();   // so redesenha quando algo da fila mudou
  }
}


String hexadecimalParaTexto(String textoHexadecimal)
{
  String resultado = "";
  textoHexadecimal.replace(" ", "");

  for (int i = 0; i < textoHexadecimal.length(); i = i + 2)
  {
    String par = textoHexadecimal.substring(i, i + 2);
    char caractere = (char)strtol(par.c_str(), NULL, 16);
    resultado = resultado + caractere;
  }
  return resultado;
}


void pedirAtualizacao()
{
  Serial1.println("AT+SEND=1:" + deviceName);
  instanteUltimoUplink = millis();
}


void conectar()
{
  Serial1.println("AT+JOIN");
  conectando = true;
  instanteJoin = millis();
}

void lerLoRa()
{
  String texto = "";
  if (Serial1.available() > 0)
  {
    texto = Serial1.readStringUntil('\n');
  }
  else if (Serial.available() > 0)
  {
    texto = Serial.readStringUntil('\n');
  }
  else
  {
    return;
  }

  texto.trim();
  Serial.println("[LORA] " + texto);

  if (texto == "AT_NO_NETWORK_JOINED")
  {
    if (!conectando)
    {
      conectar();
    }
    return;
  }

  if (texto == "AT_JOIN_OK" || texto == "AT_ALREADY_JOINED")
  {
    conectando = false;
    delay(500);
    pedirAtualizacao(); 
    return;
  }

  if (texto == "AT_JOIN_ERROR")
  {
    conectando = false;
    return;
  }

  if (texto.startsWith("AT_"))
  {
    return;
  }

  if (!texto.startsWith("RX:"))
  {
    tratarDados(texto);
    return;
  }

  int primeiroDoisPontos = texto.indexOf(':');
  int segundoDoisPontos = texto.indexOf(':', primeiroDoisPontos + 1);
  String hex = texto.substring(primeiroDoisPontos + 1, segundoDoisPontos);
  tratarDados(hexadecimalParaTexto(hex));
}


// ===== Configuracao pela pagina web (codigo do Joao) =====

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
  // Formato salvo: "id\nnome\nrestaurante"
  String saved = preferences.getString("config", "");
  int separator = saved.indexOf('\n');
  int separator2 = saved.indexOf('\n', separator + 1);
  uint32_t savedId;
  String savedName = saved.substring(separator + 1, separator2);
  String savedRestaurant = saved.substring(separator2 + 1);
  if (separator < 1 || separator2 < 0 || !lerId(saved.substring(0, separator), savedId) ||
      !nomeValido(savedName) || !nomeValido(savedRestaurant)) {
    Serial.println("Configuracao NVS invalida; usando valores padrao.");
    return;
  }
  deviceName = savedName;
  restaurante = savedRestaurant;
  establishmentId = savedId;
  Serial.println("Configuracoes recuperadas da NVS.");
}

void conectarWiFi() {
  WiFi.mode(WIFI_STA);
#ifndef WIFI_SSID
  Serial.println("Wi-Fi nao configurado: crie include/wifi_secrets.h.");
  return;
#else
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Conectando ao Wi-Fi");
  unsigned long started = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - started < 20000) {
    delay(250);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(" conectado. Configuracao em: http://");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(" timeout; continua tentando em segundo plano.");
  }
#endif
}

// Em rede real o Wi-Fi pode cair ou conectar depois do timeout do setup:
// registra cada mudanca e imprime o IP obtido.
void acompanharWiFi() {
  static bool conectadoAntes = WiFi.status() == WL_CONNECTED;
  bool conectado = WiFi.status() == WL_CONNECTED;
  if (conectado == conectadoAntes) return;
  conectadoAntes = conectado;
  if (conectado) {
    Serial.print("Wi-Fi conectado. IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Wi-Fi desconectado; tentando reconectar.");
  }
}

void mostrarPagina() {
  String page = R"HTML(<!doctype html>
<html lang="pt-BR">
<head><meta charset="utf-8"><title>IoT Pager - Configurações</title></head>
<body>
<h1>IoT Pager - Configurações</h1>
<form method="post" action="/config">
<p><label>Nome do pager (aparece na tela):<br>
<input name="device_name" maxlength="32" required value=")HTML";
  page += escaparHtml(deviceName);
  page += R"HTML("></label></p>
<p><label>Nome do restaurante (aparece na tela):<br>
<input name="restaurant_name" maxlength="32" required value=")HTML";
  page += escaparHtml(restaurante);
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
  String newRestaurant = server.arg("restaurant_name");
  newRestaurant.trim();
  if (!nomeValido(newRestaurant)) {
    server.send(400, "text/plain; charset=utf-8",
                "Informe um nome de restaurante de 1 a 32 caracteres.");
    return;
  }
  uint32_t newId;
  if (!lerId(server.arg("establishment_id"), newId)) {
    server.send(400, "text/plain; charset=utf-8",
                "Informe um ID inteiro entre 1 e 4294967295, usando somente dígitos.");
    return;
  }
  // Uma chave guarda os dois campos juntos, evitando uma gravacao pela metade.
  String saved = String(newId) + "\n" + newName + "\n" + newRestaurant;
  if (!nvsAvailable || preferences.putString("config", saved) != saved.length()) {
    Serial.println("Falha ao salvar configuracoes na NVS.");
    server.send(500, "text/plain; charset=utf-8", "Falha ao salvar configurações na NVS.");
    return;
  }
  deviceName = newName;
  restaurante = newRestaurant;
  establishmentId = newId;
  desenharTela();                  // mostra o nome novo na hora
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
  status += "\nPager: " + deviceName;
  status += "\nRestaurante: " + restaurante;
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


// Escolhe o estado da fita/motor pela fila e roda as animacoes do Eric
void atualizarLedMotor()
{
  unsigned long instanteAtual = millis();

  // 1) a fila decide o estado
  if (!estaNaFila)
  {
    if (estado != DESLIGADO)
    {
      estado = DESLIGADO;
      strip.clear();
      strip.show();
      digitalWrite(PINO_MOTOR, LOW);
    }
    return;
  }

  if (posicao > 0)
  {
    if (estado != HIBERNANDO)
    {
      estado = HIBERNANDO;
      strip.setBrightness(20);
      strip.clear();
      strip.show();
      digitalWrite(PINO_MOTOR, LOW);
      instanteAnterior = instanteAtual;
    }
  }
  else if (estado == DESLIGADO || estado == HIBERNANDO)
  {
    estado = ESPERANDO;          // posicao 0: comeca o ciclo de alerta
    strip.setBrightness(50);
    strip.clear();
    strip.show();
    instanteAnterior = instanteAtual;
  }

  // 2) animacoes (codigo do Eric)
  if (estado == HIBERNANDO)
  {
    if (instanteAtual - instanteAnterior >= 10000)
    {
      for (int i = 0; i < NUM_LEDS; i++)
      {
        strip.setPixelColor(i, strip.Color(0, 255, 0));
      }
      strip.show();
    }
    if (instanteAtual - instanteAnterior >= 10100)
    {
      instanteAnterior = instanteAtual;
      strip.clear();
      strip.show();
    }
  }

  if (estado == ESPERANDO)
  {
    if (instanteAtual - instanteAnterior >= 2000)
    {
      instanteAnterior = instanteAtual;
      ledAtual = 0;
      digitalWrite(PINO_MOTOR, HIGH);
      estado = ALERTA;
    }
  }

  if (estado == ALERTA)
  {
    if (instanteAtual - instanteAnterior >= 150)
    {
      instanteAnterior = instanteAtual;
      strip.setPixelColor(ledAtual, strip.Color(255, 0, 0));
      strip.show();
      ledAtual++;
      if (ledAtual >= NUM_LEDS)
      {
        estado = DESCANSO;
      }
    }
  }

  if (estado == DESCANSO)
  {
    if (instanteAtual - instanteAnterior >= 300)
    {
      instanteAnterior = instanteAtual;
      strip.clear();
      strip.show();
      digitalWrite(PINO_MOTOR, LOW);
      estado = ESPERANDO;
    }
  }
}

// A SETUP TÁ AQUI!!!!!!!!!!!!!!!
void setup()
{
  Serial.begin(115200);
  // while (!Serial); 
  
  Serial1.begin(9600, SERIAL_8N1, 47, 48);
  delay(1000);

  tela.init();
  tela.setRotation(3);
  tela.fillScreen(GxEPD_WHITE);
  tela.display(false);

  fontes.begin(tela);
  fontes.setForegroundColor(GxEPD_BLACK);

  pinMode(PINO_MOTOR, OUTPUT);
  digitalWrite(PINO_MOTOR, LOW);

  strip.begin();
  strip.setBrightness(20);
  strip.clear();
  strip.show();

  carregarConfiguracoes();         // nome do pager e restaurante salvos na NVS
  desenharTela();

  conectarWiFi();                  // pagina de configuracao (espera ate 20 s pelo Wi-Fi)
  server.on("/", HTTP_GET, mostrarPagina);
  server.on("/config", HTTP_POST, receberConfiguracoes);
  server.on("/status", HTTP_GET, mostrarStatus);
  server.on("/restart", HTTP_POST, reiniciarDispositivo);
  server.begin();

  Serial.println("Com debug no Lora");
  conectar(); 
}

void loop()
{
  lerLoRa();

  server.handleClient();
  acompanharWiFi();
  if (restartRequested && millis() - restartRequestedAt >= 1000)
  {
    ESP.restart();
  }

  if (conectando && millis() - instanteJoin > 30000)
  {
    conectando = false;
  }

  if (!conectando && millis() - instanteUltimoUplink > 15000)
  {
    pedirAtualizacao();
  }

  if (horaAtual() != horaDesenhada)
  {
    desenharTela();
  }

  // --- Fita de LED e motor ---
  if (TESTE_MOTOR)
  {
    digitalWrite(PINO_MOTOR, HIGH); // teste: ignora a fila e deixa o motor ligado
    return;
  }

  atualizarLedMotor();
}