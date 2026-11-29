// Contrato das mensagens LoRaWAN do IoT Pager (versao 1).
// Sem dependencias do Arduino: compila tambem no computador para testes.
// O mesmo formato e gerado pelo backend em lora_protocol.py.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pager {

// Downlink "atualizacao da fila" (backend -> pager), 13 bytes:
//   [0]      0x01 tipo/versao
//   [1..4]   establishment_id (uint32, big-endian)
//   [5..8]   iot_pager_queue_entry.id (uint32, big-endian)
//   [9..10]  posicao na fila (uint16, 1 = proximo; 0 quando nao aguarda)
//   [11]     status: 0 waiting, 1 served, 2 cancelled
//   [12]     CRC-8 (polinomio 0x07, inicial 0x00) dos bytes 0..11
// O destino e garantido pelo LoRaWAN: o TTN roteia pelo device_id
// (lora_modem_id) e cifra com as chaves de sessao daquele modem.
constexpr uint8_t kQueueUpdateType = 0x01;
constexpr size_t kQueueUpdateSize = 13;

// Uplink "presenca" (pager -> backend), 11 bytes:
//   [0]     0x81 tipo/versao
//   [1..4]  establishment_id (uint32, big-endian)
//   [5..8]  ultimo queue_entry.id recebido (0 se nenhum)
//   [9]     motivo: 0 entrada no modo LoRa, 1 sinal de vida periodico
//   [10]    CRC-8 dos bytes 0..9
constexpr uint8_t kHelloType = 0x81;
constexpr size_t kHelloSize = 11;
constexpr uint8_t kUplinkPort = 10;

enum class QueueStatus : uint8_t { Waiting = 0, Served = 1, Cancelled = 2 };

struct QueueUpdate {
  uint32_t establishmentId;
  uint32_t entryId;
  uint16_t position;
  QueueStatus status;
};

enum class DecodeResult {
  Ok,
  WrongSize,
  WrongType,
  BadCrc,
  BadStatus,
  OtherEstablishment,
};

// Linha do modem Radioenge: "RX:<hex>:<porta>:<rssi>:<snr>".
struct RxFrame {
  uint8_t data[64];
  size_t size;
  int port;
  int rssi;
  int snr;
};

uint8_t crc8(const uint8_t *data, size_t size);

// Converte "RX:..." em bytes. Retorna false se o texto estiver mal formado.
bool parseRxLine(const char *line, RxFrame &frame);

// Valida tamanho, tipo, CRC e status, e confere o estabelecimento.
DecodeResult decodeQueueUpdate(const uint8_t *data, size_t size,
                               uint32_t myEstablishmentId,
                               QueueUpdate &update);

// DevEUI em texto hex (16 digitos; aceita ':', '-' e espacos). Normaliza
// para maiusculas sem separadores em "out" (17 bytes).
bool normalizeDevEui(const char *text, char *out);

// Monta o uplink de presenca. "hex" recebe 2*kHelloSize+1 caracteres.
void encodeHelloHex(uint32_t establishmentId, uint32_t lastEntryId,
                    uint8_t reason, char *hex);

const char *decodeResultText(DecodeResult result);
const char *statusText(QueueStatus status);

}  // namespace pager
