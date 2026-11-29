#include "tela.h"

#include <atomic>
#include <qrcodegen.h>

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
std::atomic<bool> detected{false};
std::atomic<uint32_t> refreshCount{0}, failureCount{0};
QueueHandle_t queue = nullptr;
TaskHandle_t task = nullptr;
constexpr int kQrVersion = 4;
uint8_t qrBuffer[qrcodegen_BUFFER_LEN_FOR_VERSION(kQrVersion)];
uint8_t qrWork[qrcodegen_BUFFER_LEN_FOR_VERSION(kQrVersion)];

struct Frame {
  Kind kind;
  pager::Screen screen;
  uint64_t establishmentId;
  uint32_t callEnd;
  bool timedCall;
  uint16_t position, groups, callTimeout;
  uint8_t waitMinutes, remainingMinutes;
  bool configured, softAp;
  char device[129], establishment[129], qr[61];
  char status[112], detail[112], hint[112];
  char ssid[33], password[9], ip[16], clock[6], servedAt[6];
};

template <size_t N>
void copy(char (&target)[N], const String &source) {
  strlcpy(target, source.c_str(), N);
}

void post(const Frame &frame) {
  if (queue) xQueueOverwrite(queue, &frame);
}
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
void refresh(Kind kind, const String &signature, Draw draw, bool timedCall = false, uint32_t callEnd = 0) {
  bool retryAbsent = !detected && millis() - lastFullAt >= 60000;
  // Um BUSY travado poderia levar a vários timeouts seguidos na biblioteca.
  if (digitalRead(kPinEpaperBusy) == HIGH) {
    if (lastKind == Kind::None || millis() - lastFullAt >= 60000) {
      lastFullAt = millis();
      detected = false;
      ++failureCount;
      lastKind = kind;
      Serial.println("[Tela] BUSY alto antes da atualização; aguardando recuperação.");
    }
    return;
  }
  if (kind == lastKind && !retryAbsent &&
      (!detected || signature == lastSignature)) return;
  bool full = kind != lastKind || partialCount >= kPartialLimit || retryAbsent;
  if (retryAbsent) {
    epd.init();
    pinMode(kPinEpaperBusy, INPUT_PULLDOWN);
  }
  draw();
  unsigned long started = millis();
  if (timedCall && pager::deadlineReached(started, callEnd)) return;
  epd.display(!full);
  ++refreshCount;
  unsigned long elapsed = millis() - started;
  partialCount = full ? 0 : partialCount + 1;
  lastKind = kind;
  lastSignature = signature;
  // Uma atualizacao completa real mantem o BUSY ativo por mais de 1 s.
  if (full) {
    detected = elapsed > 300 && digitalRead(kPinEpaperBusy) == LOW;
    if (!detected) ++failureCount;
    lastFullAt = millis();
  }
  Serial.printf("[Tela] atualizacao %s em %lu ms%s\n", full ? "completa" : "parcial",
                elapsed, full && !detected ? " (tela nao detectada)" : "");
}


void initializePanel() {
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
  qrcode.getGenerator().setVersionRange(1, kQrVersion)
      .setErrorCorrectionLevel(QRCodeECCLevel::Medium)
      .setBuffers(qrBuffer, qrWork, sizeof(qrBuffer));
  lastKind = Kind::None;
  lastSignature = "";
}

void renderWifi(const TelaWifi &info) {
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

void renderLora(const TelaLora &info) {
  using pager::Screen;
  String signature = String(int(info.screen)) + "|" + info.device + "|" +
                     info.clock + "|" + info.link;
  if (info.screen == Screen::Waiting) {
    signature += "|" + info.establishment + "|" + info.position + "|" +
                 info.groups + "|" + info.waitMinutes + "|" + info.qrUrl;
  }
  if (info.screen == Screen::Called) signature += "|" + info.servedAt + "|" + info.remainingMinutes + "|" + info.callTimeout;

  refresh(Kind::Lora, signature, [&] {
    const uint8_t *head = u8g2_font_helvB12_te;
    const uint8_t *small = u8g2_font_helvR10_te;
    header(fit("Pager " + info.device, head, 224));
    epd.drawCircle(236, 10, 6, GxEPD_BLACK);
    epd.drawLine(236, 10, 236, 6, GxEPD_BLACK);
    epd.drawLine(236, 10, 240, 10, GxEPD_BLACK);
    text(251, 16, head, info.clock);
    String footer = "LoRa: " + info.link;
    switch (info.screen) {
      case Screen::Connecting:
        centered(56, u8g2_font_helvB18_te, "Aguardando dados");
        centered(80, small, "O pager está sincronizando a fila");
        break;
      case Screen::Available:
        centered(58, u8g2_font_helvB18_te, "Disponível");
        centered(83, head, "Entre na fila de um restaurante");
        break;
      case Screen::Waiting: {
        bool qr = info.qrUrl.length() && qrcode.generateData(info.qrUrl.c_str());
        int x = 12;
        if (qr) {
          qrcode.draw(10, 32);
          text(12, 122, u8g2_font_helvR08_te, info.qrUrl.startsWith("https://example.test/") ? "Link de teste" : "Telegram");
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
        String duration = info.callTimeout % 60 ? String(info.callTimeout) + " s"
                                               : String(info.callTimeout / 60) + " min";
        centered(73, head, "Chegue em até " + duration);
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
      case Screen::Unavailable:
        centered(54, u8g2_font_helvB18_te, "Pager indisponível");
        centered(81, small, "Confira a associação com o atendente");
        break;
      case Screen::Stale:
        centered(54, u8g2_font_helvB18_te, "Dados desatualizados");
        centered(81, small, "Aguardando nova informação da fila");
        break;
    }
    text(6, 126, u8g2_font_helvR08_te, fit(footer, u8g2_font_helvR08_te, 282));
  }, info.timedCall, info.callEnd);
}

void renderError(const String &title, const String &detail, const String &hint) {
  refresh(Kind::Error, title + "|" + detail + "|" + hint, [&] {
    header("PAGER - ERRO");
    text(4, 45, u8g2_font_helvB14_te, title);
    text(4, 70, u8g2_font_helvR10_te, fit(detail, u8g2_font_helvR10_te, 286));
    epd.drawLine(0, 110, epd.width() - 1, 110, GxEPD_BLACK);
    text(4, 124, u8g2_font_helvR08_te, hint);
  });
}

void run(void *) {
  initializePanel();
  Frame current{};
  Frame next{};
  for (;;) {
    bool received = xQueueReceive(queue, &next, pdMS_TO_TICKS(1000)) == pdPASS;
    if (!received) memcpy(&next, &current, sizeof(Frame));
    if (next.timedCall && pager::deadlineReached(millis(), next.callEnd)) {
      next.screen = pager::Screen::Available;
      next.timedCall = false;
      next.callEnd = 0;
    }
    if (memcmp(&next, &current, sizeof(Frame)) == 0 &&
        (detected || millis() - lastFullAt < 60000)) continue;
    memcpy(&current, &next, sizeof(Frame));
    switch (current.kind) {
      case Kind::None: break;
      case Kind::Wifi:
        renderWifi({current.device, current.establishmentId, current.establishment,
                    current.configured, current.softAp, current.ssid, current.password,
                    current.ip, current.status});
        break;
      case Kind::Lora:
        renderLora({current.device, current.establishment, current.screen, current.position,
                    current.groups, current.waitMinutes, current.qr, current.status,
                    current.clock, current.servedAt, current.remainingMinutes, current.callTimeout,
                    current.callEnd, current.timedCall});
        break;
      case Kind::Error: renderError(current.status, current.detail, current.hint); break;
    }
  }
}

}  // namespace

namespace tela {

void begin() {
  queue = xQueueCreate(1, sizeof(Frame));
  if (!queue || xTaskCreate(run, "pager-display", 5120, nullptr, 1, &task) != pdPASS) {
    if (queue) vQueueDelete(queue);
    queue = nullptr;
    Serial.println("[Tela] memória insuficiente; configuração e LoRa continuam.");
  }
}

bool present() { return detected.load(); }
uint32_t updates() { return refreshCount.load(); }
uint32_t failures() { return failureCount.load(); }
uint32_t stackFree() { return task ? uxTaskGetStackHighWaterMark(task) : 0; }

void showWifi(const TelaWifi &info) {
  Frame frame;
  memset(&frame, 0, sizeof(frame));
  frame.kind = Kind::Wifi;
  frame.establishmentId = info.establishmentId;
  frame.configured = info.configured;
  frame.softAp = info.softAp;
  copy(frame.device, info.device);
  copy(frame.establishment, info.establishment);
  copy(frame.ssid, info.ssid);
  copy(frame.password, info.password);
  copy(frame.ip, info.ip);
  copy(frame.status, info.status);
  post(frame);
}

void showLora(const TelaLora &info) {
  Frame frame;
  memset(&frame, 0, sizeof(frame));
  frame.kind = Kind::Lora;
  frame.screen = info.screen;
  frame.position = info.position;
  frame.groups = info.groups;
  frame.waitMinutes = info.waitMinutes;
  frame.remainingMinutes = info.remainingMinutes;
  frame.callTimeout = info.callTimeout;
  frame.callEnd = info.callEnd;
  frame.timedCall = info.timedCall;
  copy(frame.device, info.device);
  copy(frame.establishment, info.establishment);
  copy(frame.qr, info.qrUrl);
  copy(frame.status, info.link);
  copy(frame.clock, info.clock);
  copy(frame.servedAt, info.servedAt);
  post(frame);
}

void showError(const String &title, const String &detail, const String &hint) {
  Frame frame;
  memset(&frame, 0, sizeof(frame));
  frame.kind = Kind::Error;
  copy(frame.status, title);
  copy(frame.detail, detail);
  copy(frame.hint, hint);
  post(frame);
}

}  // namespace tela
