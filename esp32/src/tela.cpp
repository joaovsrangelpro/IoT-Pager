#include "tela.h"

#include <GxEPD2_BW.h>
#include <U8g2_for_Adafruit_GFX.h>

namespace {

constexpr int kPinCs = 10;
constexpr int kPinDc = 14;
constexpr int kPinRst = 15;
constexpr int kPinBusy = 16;
// Atualizacoes parciais seguidas antes de uma completa (evita fantasmas).
constexpr int kPartialLimit = 10;

GxEPD2_290_T94_V2 modeloTela(kPinCs, kPinDc, kPinRst, kPinBusy);
GxEPD2_BW<GxEPD2_290_T94_V2, GxEPD2_290_T94_V2::HEIGHT> epd(modeloTela);
U8G2_FOR_ADAFRUIT_GFX fontes;

enum class Kind { None, Wifi, Lora, Error };
Kind lastKind = Kind::None;
String lastSignature;
int partialCount = 0;
bool detected = false;

void text(int x, int y, const uint8_t *font, const String &value) {
  fontes.setFont(font);
  fontes.setCursor(x, y);
  fontes.print(value);
}

int textWidth(const uint8_t *font, const String &value) {
  fontes.setFont(font);
  return fontes.getUTF8Width(value.c_str());
}

void header(const String &title) {
  epd.fillScreen(GxEPD_WHITE);
  fontes.setForegroundColor(GxEPD_BLACK);
  fontes.setBackgroundColor(GxEPD_WHITE);
  text(4, 15, u8g2_font_helvB12_te, title);
  epd.drawLine(0, 20, epd.width() - 1, 20, GxEPD_BLACK);
}

// Desenha somente se algo mudou. Troca de tela ou muitas parciais seguidas
// usam atualizacao completa; o restante usa a parcial (display(true)).
template <typename Draw>
void refresh(Kind kind, const String &signature, Draw draw) {
  if (kind == lastKind && signature == lastSignature) return;
  bool full = kind != lastKind || partialCount >= kPartialLimit;
  draw();
  unsigned long started = millis();
  epd.display(!full);
  unsigned long elapsed = millis() - started;
  partialCount = full ? 0 : partialCount + 1;
  lastKind = kind;
  lastSignature = signature;
  // Uma atualizacao completa real mantem o BUSY ativo por mais de 1 s.
  if (full) detected = elapsed > 300;
  Serial.printf("[Tela] atualizacao %s em %lu ms%s\n", full ? "completa" : "parcial",
                elapsed, full && !detected ? " (tela nao detectada)" : "");
}

}  // namespace

namespace tela {

void begin() {
  // O GxEPD2 escreve nestes pinos antes de configura-los; o nucleo Arduino
  // 3.x registra erro nesse caso. Configurar antes evita o ruido no log.
  pinMode(kPinCs, OUTPUT);
  pinMode(kPinDc, OUTPUT);
  pinMode(kPinRst, OUTPUT);
  epd.init();
  // Com o pull-down, uma tela ausente nao deixa o BUSY flutuando em nivel
  // alto, o que faria a biblioteca esperar o timeout a cada atualizacao.
  pinMode(kPinBusy, INPUT_PULLDOWN);
  epd.setRotation(3);
  fontes.begin(epd);
  fontes.setFontMode(1);
  lastKind = Kind::None;
  lastSignature = "";
}

bool present() { return detected; }

void showWifi(const TelaWifi &info) {
  String signature = info.device + "|" + info.establishmentId + "|" +
                     info.configured + info.softAp + "|" + info.ssid + "|" +
                     info.password + "|" + info.ip + "|" + info.status;
  refresh(Kind::Wifi, signature, [&] {
    header("PAGER - CONFIGURACAO");
    const uint8_t *font = u8g2_font_helvR10_te;
    text(4, 35, font, "Dispositivo: " + info.device);
    text(4, 49, font, "Estabelecimento: " + String(info.establishmentId));
    text(4, 63, font, String("Modo: WIFI") + (info.softAp ? " (AP do pager)" : ""));
    text(4, 77, font, "Rede: " + info.ssid);
    if (info.softAp && info.password.length()) {
      text(160, 77, font, "Senha: " + info.password);
    }
    text(4, 91, font, "IP: " + info.ip);
    text(4, 105, u8g2_font_helvB10_te, "Status: " + info.status);
    text(160, 105, font, info.configured ? "Config: OK" : "Config: PENDENTE");
    epd.drawLine(0, 110, epd.width() - 1, 110, GxEPD_BLACK);
    text(4, 124, u8g2_font_helvR08_te,
         "Configure em http://" + info.ip + "  -  LoRa: botao na pagina");
  });
}

void showLora(const TelaLora &info) {
  String signature = info.device + "|" + info.establishmentId + "|" +
                     info.hasData + "|" + info.position + "|" +
                     int(info.status) + "|" + info.link + "|" + info.updated;
  refresh(Kind::Lora, signature, [&] {
    header("FILA DE ATENDIMENTO");
    const uint8_t *small = u8g2_font_helvR10_te;
    if (!info.hasData) {
      text(4, 52, u8g2_font_helvB14_te, "Aguardando dados");
      text(4, 72, small, "da fila pelo LoRa...");
    } else if (info.status == pager::QueueStatus::Waiting) {
      text(8, 40, u8g2_font_helvB10_te, "POSICAO");
      String number = info.position < 10 ? "0" + String(info.position)
                                         : String(info.position);
      const uint8_t *big = u8g2_font_logisoso50_tn;
      int width = textWidth(big, number);
      text(max(4, 70 - width / 2), 100, big, number);
    } else {
      // Aviso em destaque: chamado (served) ou cancelado.
      epd.fillRect(4, 26, 136, 78, GxEPD_BLACK);
      fontes.setForegroundColor(GxEPD_WHITE);
      fontes.setBackgroundColor(GxEPD_BLACK);
      bool served = info.status == pager::QueueStatus::Served;
      text(14, 62, u8g2_font_helvB18_te, served ? "SUA VEZ!" : "CANCELADO");
      text(14, 86, small, served ? "Dirija-se ao balcao" : "Fale com o atendente");
      fontes.setForegroundColor(GxEPD_BLACK);
      fontes.setBackgroundColor(GxEPD_WHITE);
    }
    int x = 150;
    text(x, 38, small, "Estab.: " + String(info.establishmentId));
    if (info.hasData) {
      text(x, 56, u8g2_font_helvB10_te, String("Status: ") + pager::statusText(info.status));
    }
    text(x, 74, small, "LoRa: " + info.link);
    text(x, 92, small, info.updated.length() ? "Atualizado: " + info.updated
                                             : String("Sem atualizacao"));
    epd.drawLine(0, 110, epd.width() - 1, 110, GxEPD_BLACK);
    text(4, 124, u8g2_font_helvR08_te,
         info.device + "  -  segure o botao central 3 s: configuracao");
  });
}

void showError(const String &title, const String &detail, const String &hint) {
  refresh(Kind::Error, title + "|" + detail + "|" + hint, [&] {
    header("PAGER - ERRO");
    text(4, 45, u8g2_font_helvB14_te, title);
    text(4, 70, u8g2_font_helvR10_te, detail);
    epd.drawLine(0, 110, epd.width() - 1, 110, GxEPD_BLACK);
    text(4, 124, u8g2_font_helvR08_te, hint);
  });
}

}  // namespace tela
