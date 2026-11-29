#include "pager_protocol.h"

#include <stdlib.h>
#include <string.h>

namespace pager {

namespace {

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

uint32_t readU32(const uint8_t *p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

void writeU32(uint8_t *p, uint32_t v) {
  p[0] = v >> 24;
  p[1] = v >> 16;
  p[2] = v >> 8;
  p[3] = v;
}

// Le um inteiro com sinal ate o proximo ':' ou o fim. Avanca "text".
bool readInt(const char *&text, int &value) {
  char *end = nullptr;
  long parsed = strtol(text, &end, 10);
  if (end == text || (*end != ':' && *end != '\0')) return false;
  value = static_cast<int>(parsed);
  text = *end == ':' ? end + 1 : end;
  return true;
}

}  // namespace

uint8_t crc8(const uint8_t *data, size_t size) {
  uint8_t crc = 0;
  for (size_t i = 0; i < size; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc & 0x80) ? uint8_t((crc << 1) ^ 0x07) : uint8_t(crc << 1);
    }
  }
  return crc;
}

bool parseRxLine(const char *line, RxFrame &frame) {
  if (strncmp(line, "RX:", 3) != 0) return false;
  const char *p = line + 3;
  frame.size = 0;
  while (*p && *p != ':') {
    if (*p == ' ') { p++; continue; }
    int high = hexValue(p[0]);
    int low = p[1] ? hexValue(p[1]) : -1;
    if (high < 0 || low < 0 || frame.size >= sizeof(frame.data)) return false;
    frame.data[frame.size++] = uint8_t((high << 4) | low);
    p += 2;
  }
  if (*p != ':' || frame.size == 0) return false;
  p++;
  return readInt(p, frame.port) && readInt(p, frame.rssi) &&
         readInt(p, frame.snr) && *p == '\0';
}

DecodeResult decodeQueueUpdate(const uint8_t *data, size_t size,
                               uint32_t myEstablishmentId,
                               QueueUpdate &update) {
  if (size != kQueueUpdateSize) return DecodeResult::WrongSize;
  if (data[0] != kQueueUpdateType) return DecodeResult::WrongType;
  if (crc8(data, kQueueUpdateSize - 1) != data[kQueueUpdateSize - 1]) {
    return DecodeResult::BadCrc;
  }
  if (data[11] > uint8_t(QueueStatus::Cancelled)) return DecodeResult::BadStatus;
  QueueUpdate decoded;
  decoded.establishmentId = readU32(data + 1);
  decoded.entryId = readU32(data + 5);
  decoded.position = uint16_t((data[9] << 8) | data[10]);
  decoded.status = QueueStatus(data[11]);
  if (decoded.establishmentId != myEstablishmentId) {
    return DecodeResult::OtherEstablishment;
  }
  update = decoded;
  return DecodeResult::Ok;
}

bool normalizeDevEui(const char *text, char *out) {
  static const char digits[] = "0123456789ABCDEF";
  size_t count = 0;
  for (const char *p = text; *p; p++) {
    if (*p == ':' || *p == ' ' || *p == '-') continue;
    int value = hexValue(*p);
    if (value < 0 || count >= 16) return false;
    out[count++] = digits[value];
  }
  out[count] = '\0';
  return count == 16;
}

void encodeHelloHex(uint32_t establishmentId, uint32_t lastEntryId,
                    uint8_t reason, char *hex) {
  uint8_t data[kHelloSize];
  data[0] = kHelloType;
  writeU32(data + 1, establishmentId);
  writeU32(data + 5, lastEntryId);
  data[9] = reason;
  data[10] = crc8(data, kHelloSize - 1);
  static const char digits[] = "0123456789ABCDEF";
  for (size_t i = 0; i < kHelloSize; i++) {
    hex[2 * i] = digits[data[i] >> 4];
    hex[2 * i + 1] = digits[data[i] & 0x0F];
  }
  hex[2 * kHelloSize] = '\0';
}

const char *decodeResultText(DecodeResult result) {
  switch (result) {
    case DecodeResult::Ok: return "ok";
    case DecodeResult::WrongSize: return "tamanho invalido";
    case DecodeResult::WrongType: return "tipo desconhecido";
    case DecodeResult::BadCrc: return "CRC invalido";
    case DecodeResult::BadStatus: return "status invalido";
    case DecodeResult::OtherEstablishment: return "de outro estabelecimento";
  }
  return "?";
}

const char *statusText(QueueStatus status) {
  switch (status) {
    case QueueStatus::Waiting: return "AGUARDANDO";
    case QueueStatus::Served: return "SUA VEZ!";
    case QueueStatus::Cancelled: return "CANCELADO";
  }
  return "?";
}

}  // namespace pager
