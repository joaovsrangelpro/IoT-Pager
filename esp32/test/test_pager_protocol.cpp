// Testes do protocolo LoRa do pager, executados no computador (sem placa):
//   c++ -std=c++17 -Wall -Wextra -I src test/test_pager_protocol.cpp \
//       src/pager_protocol.cpp src/pager_session.cpp -o /tmp/test_pager && /tmp/test_pager
// Os vetores sao os mesmos de tests/test_lora_protocol.py (backend).
#include <stdio.h>
#include <string.h>

#include "pager_protocol.h"
#include "pager_session.h"
#include "pager_outputs.h"
#include "pager_http.h"
#include "line_buffer.h"

using namespace pager;

static int failures = 0;
#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      printf("FALHOU %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
      failures++;                                                     \
    }                                                                 \
  } while (0)

// establishment 3, entrada 42, posicao 5, waiting
static const char *kWaiting = "RX:01000000030000002A0005007B:10:-70:7";
// establishment 3, entrada 42, posicao 0, served
static const char *kServed = "RX:01000000030000002A0000013D:10:-91:-3";

static DecodeResult decodeLine(const char *line, uint32_t est, QueueUpdate &update) {
  RxFrame frame;
  if (!parseRxLine(line, frame)) return DecodeResult::WrongSize;
  return decodeQueueUpdate(frame.data, frame.size, est, update);
}

#define PAGER_VECTOR(name, hex) static const char *k##name = hex;
#include "../../tests/fixtures/pager_vectors.inc"
#undef PAGER_VECTOR

static RxFrame snapshotFrame(const char *hex) {
  char line[100];
  snprintf(line, sizeof(line), "RX:%s:10:-75:4", hex);
  RxFrame frame = {};
  CHECK(parseRxLine(line, frame));
  return frame;
}

static void checkSnapshots() {
  Snapshot update = {};
  RxFrame frame = snapshotFrame(kWAIT_LARGE);
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::Ok);
  CHECK(update.entryId == INT64_MAX && update.position == 2 && update.groups == 7 &&
        update.waitMinutes == 9 && update.nonce == 123);
  CHECK(decodeSnapshot(frame, 3, update) == DecodeResult::OtherEstablishment);
  frame.port = 5;
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::WrongPort);
  frame.port = 10;
  frame.size--;
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::WrongSize);
  frame.size++;
  frame.data[0] = 0x30;
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::WrongType);
  frame.data[0] = 0x25;
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::BadCrc);
  frame.data[32] = crc8(frame.data, 32);
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::BadStatus);
  frame.data[0] = 0x20;
  frame.data[9] = 0x80;
  frame.data[32] = crc8(frame.data, 32);
  CHECK(decodeSnapshot(frame, 4294967299ULL, update) == DecodeResult::BadFields);
  char hex[2 * kPresenceSize + 1];
  encodePresenceHex(4294967299ULL, 123, 0, hex);
  CHECK(strcmp(hex, kPRESENCE) == 0);

  Snapshot free, call, callLong, conflict, cancelled;
  CHECK(decodeSnapshot(snapshotFrame(kFREE), 3, free) == DecodeResult::Ok);
  CHECK(decodeSnapshot(snapshotFrame(kCALL), 3, call) == DecodeResult::Ok);
  CHECK(call.servedAge == 20 && call.callTimeout == 120);
  CHECK(decodeSnapshot(snapshotFrame(kCALL_LONG), 3, callLong) == DecodeResult::Ok);
  CHECK(callLong.callTimeout == 300 && callLong.servedAge == 20);
  CHECK(decodeSnapshot(snapshotFrame(kCONFLICT), 3, conflict) == DecodeResult::Ok);
  Session longer;
  longer.challenge(123, 0);
  CHECK(longer.accept(callLong, 1000));
  CHECK(longer.alertRemaining(1000) > 270000);
  CHECK(longer.accept(conflict, 2000));
  CHECK(longer.screen(2000) == Screen::Unavailable && !longer.alertRemaining(2000));
  RxFrame legacy = snapshotFrame(kCALL_PREVIOUS);
  CHECK(decodeSnapshot(legacy, 3, update) == DecodeResult::BadFields);
  CHECK(crc8(legacy.data, legacy.size - 1) == legacy.data[legacy.size - 1]);
  legacy.data[0] = 0x31;  // revisão de tipo inexistente, com CRC válido
  legacy.data[legacy.size - 1] = crc8(legacy.data, legacy.size - 1);
  CHECK(decodeSnapshot(legacy, 3, update) == DecodeResult::WrongType);
  Session rebooted;
  CHECK(!rebooted.accept(call, 1000));
  rebooted.challenge(124, 1000);
  CHECK(!rebooted.accept(call, 1500));  // mensagem retida da sessão anterior
  CHECK(rebooted.screen(1500) == Screen::Connecting);
  call.nonce = 123;
  CHECK(!deadlineReached(UINT32_MAX - 5, 9));
  CHECK(deadlineReached(9, 9) && deadlineReached(11, 9));
  CHECK(decodeSnapshot(snapshotFrame(kCANCEL), 3, cancelled) == DecodeResult::Ok);
  Session session;
  uint32_t start = UINT32_MAX - 1500;
  CHECK(session.screen(start) == Screen::Connecting);
  CHECK(!session.accept(call, start));  // cold boot with an unsolicited downlink
  session.challenge(124, start);
  CHECK(!session.accept(call, start + 1000));
  session.challenge(123, start);
  CHECK(!session.accept(free, start + kSyncWindowMs + 1));
  CHECK(!session.accept(free, start + 1000, free.serverEpoch + 120));
  CHECK(session.accept(free, start + 1000));
  CHECK(session.screen(start + 1000) == Screen::Available);
  CHECK(!session.accept(free, start + 2000));
  CHECK(session.accept(call, start + 3000));
  CHECK(session.screen(start + 3000) == Screen::Called);
  CHECK(!session.accept(free, start + 4000));
  uint32_t remaining = session.alertRemaining(start + 3000);
  CHECK(remaining > 0 && remaining < 100000);
  Snapshot repeated = call;
  repeated.serverEpoch += 10;
  repeated.servedAge = 0;  // must never renew the window for this entry
  CHECK(session.accept(repeated, start + 13000));
  CHECK(session.alertRemaining(start + 13000) == remaining - 10000);
  CHECK(session.screen(start + 3000 + remaining) == Screen::Available);
  CHECK(session.screen(start + 13000 + kQueueStaleMs) == Screen::Stale);
  session.disconnect();
  CHECK(session.screen(start + 14000) == Screen::Stale);
  session.challenge(124, start + 14000);
  CHECK(session.screen(start + 14000) == Screen::Stale);
  CHECK(!session.accept(repeated, start + 15000));

  cancelled.nonce = 124;
  cancelled.serverEpoch = repeated.serverEpoch + 4;
  CHECK(session.accept(cancelled, start + 15000));
  CHECK(session.screen(start + 15000) == Screen::Cancelled);
  CHECK(session.screen(start + 27000) == Screen::Available);
  cancelled.serverEpoch += 12;
  CHECK(session.accept(cancelled, start + 27000));
  CHECK(session.screen(start + 27000) == Screen::Available);
  Snapshot reused = call;
  reused.nonce = 124;
  reused.serverEpoch = cancelled.serverEpoch + 1;
  reused.entryId++;
  reused.status = QueueStatus::Waiting;
  reused.position = 1;
  reused.servedAge = 0;
  CHECK(session.accept(reused, start + 28000));
  CHECK(session.screen(start + 28000) == Screen::Waiting);

  using outputs::Mode;
  CHECK(!outputs::levels(Mode::Off, 0).motor && !outputs::levels(Mode::Off, 0).red);
  CHECK(!outputs::levels(Mode::Waiting, 0).motor && outputs::levels(Mode::Waiting, 0).green);
  CHECK(outputs::levels(Mode::Called, 499).motor && outputs::levels(Mode::Called, 499).red);
  CHECK(!outputs::levels(Mode::Called, 500).motor && !outputs::levels(Mode::Called, 500).red);
  CHECK(outputs::levels(Mode::Called, 1000).motor && outputs::levels(Mode::Called, 1000).red);
}

static void checkIngressAndStress() {
  using pager::RequestState;
  size_t length = 0;
  auto inspect = [&](const char *text) { return pager::inspectRequest(text, strlen(text), length); };
  CHECK(inspect("GET /resources HTTP/1.1\r\nHost: pager\r\n") == RequestState::Incomplete);
  CHECK(inspect("GET /resources HTTP/1.1\r\nHost: pager\r\n\r\n") == RequestState::Accepted);
  const char *form = "POST /config HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 4\r\n\r\nx=32";
  CHECK(inspect(form) == RequestState::Accepted && length == strlen(form));
  CHECK(inspect("POST / HTTP/1.1\r\nContent-Length: 9999999999999\r\n\r\n") == RequestState::TooLarge);
  CHECK(inspect("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n") == RequestState::Invalid);
  CHECK(inspect("POST / HTTP/1.1\r\nContent-Length: 0\r\nContent-Length: 1\r\n\r\n") == RequestState::Invalid);
  CHECK(inspect("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n") == RequestState::Invalid);
  CHECK(inspect("POST / HTTP/1.1\r\nContent-Type: multipart/form-data\r\n\r\n") == RequestState::Invalid);
  CHECK(inspect("GET / HTTP/1.1\rX\r\n\r\n") == RequestState::Invalid);
  char longHeader[pager::kHttpHeaders];
  memset(longHeader, 'x', sizeof(longHeader));
  CHECK(pager::inspectRequest(longHeader, sizeof(longHeader), length) == RequestState::TooLarge);

  LineBuffer<8> line;
  for (unsigned i = 0; i < 100; ++i) CHECK(line.feed('x') == LineResult::Pending);
  for (char c : "AT_OK") if (c) CHECK(line.feed(c) == LineResult::Pending);
  CHECK(line.feed('\r') == LineResult::Discarded);
  CHECK(line.feed('\n') == LineResult::Pending);
  CHECK(line.feed('A') == LineResult::Pending);
  CHECK(line.feed('\r') == LineResult::Ready && strcmp(line.data(), "A") == 0);

  uint32_t start = UINT32_MAX - 1000;
  Session session;
  session.challenge(123, start);
  Snapshot snapshot{};
  CHECK(decodeSnapshot(snapshotFrame(kCALL), 3, snapshot) == DecodeResult::Ok);
  uint32_t epoch = snapshot.serverEpoch;
  for (unsigned i = 0; i < 1200; ++i) {
    uint32_t now = start + 1000 * (i + 1);
    snapshot.serverEpoch = epoch + i;
    snapshot.entryId = 42 + i / 3;
    snapshot.status = i % 3 == 0 ? QueueStatus::Waiting :
                      i % 3 == 1 ? QueueStatus::Served : QueueStatus::Cancelled;
    CHECK(session.accept(snapshot, now));
    CHECK(!session.accept(snapshot, now + 1));  // cada duplicata é rejeitada
    CHECK(session.screen(now) == (i % 3 == 0 ? Screen::Waiting :
                                  i % 3 == 1 ? Screen::Called : Screen::Cancelled));
    if (i % 3 == 1) CHECK(session.alertRemaining(now) <= 120000);
  }
  session.tick(start + 1200000 + kQueueStaleMs);
  CHECK(session.screen(start + 1200000 + kQueueStaleMs) == Screen::Stale);
  CHECK(session.screen(start + 1200000) == Screen::Stale);  // não reaparece após um giro completo
}

// Recebe do teste de aceitação os downlinks reais que passaram pelo gateway.
static int replay() {
  unsigned long long establishment;
  unsigned nonce;
  if (scanf("%llu %u", &establishment, &nonce) != 2) return 2;
  Session session;
  session.challenge(nonce, 0);
  unsigned now, expected;
  char hex[67];
  while (scanf("%u %u %66s", &now, &expected, hex) == 3) {
    if (strcmp(hex, "disconnect") == 0) session.disconnect();
    else if (strcmp(hex, "tick") != 0) {
      Snapshot message;
      if (decodeSnapshot(snapshotFrame(hex), establishment, message) != DecodeResult::Ok ||
          !session.accept(message, now)) return 3;
    }
    unsigned screen = unsigned(session.screen(now));
    if (screen != expected) {
      fprintf(stderr, "t=%u: tela %u, esperado %u\n", now, screen, expected);
      return 4;
    }
  }
  return feof(stdin) ? 0 : 5;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--replay") == 0) return replay();
  checkSnapshots();
  checkIngressAndStress();
  // CRC-8/SMBUS: valor de verificacao padrao.
  CHECK(crc8(reinterpret_cast<const uint8_t *>("123456789"), 9) == 0xF4);

  char eui[17];
  CHECK(normalizeDevEui("48:df:d7:81:37:59:e4:23", eui) &&
        strcmp(eui, "48DFD7813759E423") == 0);
  CHECK(!normalizeDevEui("48DFD781", eui));
  CHECK(!normalizeDevEui("48DFD7813759E42Z", eui));
  CHECK(!normalizeDevEui("48DFD7813759E4230", eui));

  RxFrame frame;
  CHECK(parseRxLine(kWaiting, frame));
  CHECK(frame.size == kQueueUpdateSize && frame.port == 10 &&
        frame.rssi == -70 && frame.snr == 7);
  CHECK(parseRxLine("RX:4a616e:2:-70:28", frame) && frame.size == 3 &&
        frame.data[0] == 'J');  // exemplo do material da disciplina
  CHECK(!parseRxLine("TX:4a616e:2:-70:28", frame));
  CHECK(!parseRxLine("RX:4a616:2:-70:28", frame));     // hex impar
  CHECK(!parseRxLine("RX:4a61zz:2:-70:28", frame));    // nao hex
  CHECK(!parseRxLine("RX:4a616e:2:-70", frame));       // campo faltando
  CHECK(!parseRxLine("RX::2:-70:28", frame));          // sem dados
  CHECK(!parseRxLine("RX:4a616e:2:-70:28:9", frame));  // campo extra

  QueueUpdate update = {};
  CHECK(decodeLine(kWaiting, 3, update) == DecodeResult::Ok);
  CHECK(update.establishmentId == 3 && update.entryId == 42 &&
        update.position == 5 && update.status == QueueStatus::Waiting);
  CHECK(decodeLine(kServed, 3, update) == DecodeResult::Ok);
  CHECK(update.position == 0 && update.status == QueueStatus::Served);

  // Pertinencia: fila de outro estabelecimento.
  CHECK(decodeLine(kWaiting, 4, update) == DecodeResult::OtherEstablishment);

  // Integridade: posicao alterada (5 -> 6) mantendo o CRC antigo.
  CHECK(decodeLine("RX:01000000030000002A0006007B:10:-70:7", 3, update) ==
        DecodeResult::BadCrc);
  // Tamanho: o texto de exemplo da disciplina ("Jan") nao e da fila.
  CHECK(decodeLine("RX:4a616e:2:-70:28", 3, update) == DecodeResult::WrongSize);
  // Tipo desconhecido com CRC correto.
  uint8_t wrongType[kQueueUpdateSize] = {0x02};
  wrongType[12] = crc8(wrongType, 12);
  CHECK(decodeQueueUpdate(wrongType, sizeof(wrongType), 3, update) ==
        DecodeResult::WrongType);
  // Status fora do enum (3) com CRC correto.
  uint8_t badStatus[kQueueUpdateSize] = {0x01, 0, 0, 0, 3, 0, 0, 0, 42, 0, 1, 3, 0};
  badStatus[12] = crc8(badStatus, 12);
  CHECK(decodeQueueUpdate(badStatus, sizeof(badStatus), 3, update) ==
        DecodeResult::BadStatus);
  // Uma mensagem rejeitada nao altera a ultima atualizacao valida.
  CHECK(update.status == QueueStatus::Served);

  char hex[2 * kHelloSize + 1];
  encodeHelloHex(3, 42, 0, hex);
  CHECK(strcmp(hex, "81000000030000002A00B3") == 0);

  if (failures) {
    printf("%d falha(s)\n", failures);
    return 1;
  }
  printf("Todos os testes do protocolo passaram.\n");
  return 0;
}
