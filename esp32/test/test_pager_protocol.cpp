// Testes do protocolo LoRa do pager, executados no computador (sem placa):
//   c++ -std=c++17 -Wall -Wextra -I src test/test_pager_protocol.cpp \
//       src/pager_protocol.cpp -o /tmp/test_pager && /tmp/test_pager
// Os vetores sao os mesmos de tests/test_lora_protocol.py (backend).
#include <stdio.h>
#include <string.h>

#include "pager_protocol.h"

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

int main() {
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
