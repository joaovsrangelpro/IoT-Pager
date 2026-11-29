#include "tela.h"

#include <GxEPD2_BW.h>
#include <QRCodeGFX.h>
#include <SPI.h>

#include "pager_pins.h"
#include <U8g2_for_Adafruit_GFX.h>

namespace {

// Atualizacoes parciais seguidas antes de uma completa (evita fantasmas).
constexpr int kPartialLimit = 10;

GxEPD2_290_T94_V2 modeloTela(kPinEpaperCs, kPinEpaperDc, kPinEpaperRst, kPinEpaperBusy);
GxEPD2_BW<GxEPD2_290_T94_V2, GxEPD2_290_T94_V2::HEIGHT> epd(modeloTela);
U8G2_FOR_ADAFRUIT_GFX fontes;
QRCodeGFX qrcode(epd);

enum class Kind { None, Wifi, Lora, Error };
Kind lastKind = Kind::None;
String lastSignature;
int partialCount = 0;
bool detected = false;
uint32_t lastFullAt = 0;

void text(int x, int y, const uint8_t *font, const String &value) {
  fontes.setFont(font);
  fontes.setCursor(x, y);
  fontes.print(value);
}

int textWidth(const uint8_t *font, const String &value) {
  fontes.setFont(font);
  return fontes.getUTF8Width(value.c_str());
}

String fit(const String &value, const uint8_t *font, int width) {
  if (textWidth(font, value) <= width) return value;
  size_t end = value.length();
  while (end) {
    do { --end; } while (end && (uint8_t(value[end]) & 0xC0) == 0x80);
    String clipped = value.substring(0, end) + "...";
    if (textWidth(font, clipped) <= width) return clipped;
  }
  return "";
}

void centered(int y, const uint8_t *font, const String &value) {
  String line = fit(value, font, epd.width() - 12);
  text((epd.width() - textWidth(font, line)) / 2, y, font, line);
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
  bool retryAbsent = !detected && millis() - lastFullAt >= 60000;
  if (kind == lastKind && !retryAbsent &&
      (!detected || signature == lastSignature)) return;
  bool full = kind != lastKind || partialCount >= kPartialLimit || retryAbsent;
  if (retryAbsent) {
    epd.init();
    pinMode(kPinEpaperBusy, INPUT_PULLDOWN);
  }
  draw();
  unsigned long started = millis();
  epd.display(!full);
  unsigned long elapsed = millis() - started;
  partialCount = full ? 0 : partialCount + 1;
  lastKind = kind;
  lastSignature = signature;
  // Uma atualizacao completa real mantem o BUSY ativo por mais de 1 s.
  if (full) {
    detected = elapsed > 300 && digitalRead(kPinEpaperBusy) == LOW;
    lastFullAt = millis();
  }
  Serial.printf("[Tela] atualizacao %s em %lu ms%s\n", full ? "completa" : "parcial",
                elapsed, full && !detected ? " (tela nao detectada)" : "");
}

}  // namespace

namespace tela {

void begin() {
  // O GxEPD2 escreve nestes pinos antes de configura-los; o nucleo Arduino
  // 3.x registra erro nesse caso. Configurar antes evita o ruido no log.
  pinMode(kPinEpaperCs, OUTPUT);
  pinMode(kPinEpaperDc, OUTPUT);
  pinMode(kPinEpaperRst, OUTPUT);
  SPI.begin(kPinEpaperSck, -1, kPinEpaperMosi, kPinEpaperCs);
  epd.init();
  // Com o pull-down, uma tela ausente nao deixa o BUSY flutuando em nivel
  // alto, o que faria a biblioteca esperar o timeout a cada atualizacao.
  pinMode(kPinEpaperBusy, INPUT_PULLDOWN);
  epd.setRotation(3);
  fontes.begin(epd);
  fontes.setFontMode(1);
  qrcode.setScale(2).setColors(GxEPD_WHITE, GxEPD_BLACK);
  qrcode.getGenerator().setVersionRange(1, 4).setErrorCorrectionLevel(QRCodeECCLevel::Medium);
  lastKind = Kind::None;
  lastSignature = "";
}

bool present() { return detected; }

void showWifi(const TelaWifi &info) {
  String signature = info.device + "|" + info.establishmentId + "|" + info.establishment + "|" +
                     info.configured + info.softAp + "|" + info.ssid + "|" +
                     info.password + "|" + info.ip + "|" + info.status;
  refresh(Kind::Wifi, signature, [&] {
    header("PAGER - CONFIGURACAO");
    const uint8_t *font = u8g2_font_helvR10_te;
    text(4, 35, font, fit("Dispositivo: " + info.device, font, 286));
    text(4, 49, font, fit("Estabelecimento: " +
         (info.establishment.isEmpty() ? String(info.establishmentId) : info.establishment), font, 286));
    text(4, 63, font, String("Modo: WIFI") + (info.softAp ? " (AP do pager)" : ""));
    text(4, 77, font, fit("Rede: " + info.ssid, font, info.softAp ? 150 : 286));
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
  using pager::Screen;
  String signature = String(int(info.screen)) + "|" + info.device + "|" +
                     info.clock + "|" + info.link;
  if (info.screen == Screen::Waiting) {
    signature += "|" + info.establishment + "|" + info.position + "|" +
                 info.groups + "|" + info.waitMinutes + "|" + info.qrUrl;
  }
  if (info.screen == Screen::Called) signature += "|" + info.servedAt + "|" + info.remainingMinutes;

  refresh(Kind::Lora, signature, [&] {
    const uint8_t *head = u8g2_font_helvB12_te;
    const uint8_t *small = u8g2_font_helvR10_te;
    header(fit("Pager " + info.device, head, 224));
    fontes.setFont(u8g2_font_open_iconic_all_2x_t);
    fontes.drawGlyph(229, 17, 123);
    text(251, 16, head, info.clock);
    String footer = "LoRa: " + info.link;
    switch (info.screen) {
      case Screen::Connecting:
        centered(56, u8g2_font_helvB18_te, "Aguardando dados");
        centered(80, small, "O pager está sincronizando a fila");
        break;
      case Screen::Available:
        centered(58, u8g2_font_helvB24_te, "Disponível");
        centered(83, head, "Entre na fila de um restaurante");
        break;
      case Screen::Waiting: {
        bool qr = info.qrUrl.length() && qrcode.generateData(info.qrUrl.c_str());
        int x = 12;
        if (qr) {
          qrcode.draw(10, 32);
          text(22, 122, u8g2_font_helvR08_te, "Acesse");
          x = 99;
        }
        text(x, 37, u8g2_font_helvR08_te, "Restaurante");
        text(x, 55, u8g2_font_helvB14_te, fit(info.establishment, u8g2_font_helvB14_te, 290 - x));
        text(x, 81, u8g2_font_helvB18_te, String(info.position) + "º na fila");
        text(x, 99, small, info.waitMinutes == pager::kUnknownWait ?
             String("Estimativa indisponível") : "Espera: ~" + String(info.waitMinutes) + " min");
        text(x, 116, small, "Fila: " + String(info.groups) +
             (info.groups == 1 ? " grupo" : " grupos"));
        text(x, 127, u8g2_font_helvR08_te, fit(footer, u8g2_font_helvR08_te, 290 - x));
        return;
      }
      case Screen::Called: {
        centered(51, u8g2_font_helvB18_te, "Chegou sua vez!");
        centered(73, head, "Chegue em até 5 minutos");
        centered(91, head, "para garantir sua entrada.");
        String call = "Liberada às " + info.servedAt;
        if (info.remainingMinutes) call += " · restam ~" + String(info.remainingMinutes) + " min";
        centered(110, small, call);
        break;
      }
      case Screen::Cancelled:
        centered(54, u8g2_font_helvB18_te, "Atendimento cancelado");
        centered(81, small, "Consulte o atendente para voltar à fila");
        break;
      case Screen::Stale:
        centered(54, u8g2_font_helvB18_te, "Dados desatualizados");
        centered(81, small, "Aguardando nova informação da fila");
        break;
    }
    text(6, 126, u8g2_font_helvR08_te, fit(footer, u8g2_font_helvR08_te, 282));
  });
}

void showError(const String &title, const String &detail, const String &hint) {
  refresh(Kind::Error, title + "|" + detail + "|" + hint, [&] {
    header("PAGER - ERRO");
    text(4, 45, u8g2_font_helvB14_te, title);
    text(4, 70, u8g2_font_helvR10_te, fit(detail, u8g2_font_helvR10_te, 286));
    epd.drawLine(0, 110, epd.width() - 1, 110, GxEPD_BLACK);
    text(4, 124, u8g2_font_helvR08_te, hint);
  });
}

}  // namespace tela
