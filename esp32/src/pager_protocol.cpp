#include "pager_protocol.h"

#include <errno.h>
#include <limits.h>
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

uint64_t readU64(const uint8_t *p) {
  return (uint64_t(readU32(p)) << 32) | readU32(p + 4);
}

uint16_t readU16(const uint8_t *p) {
  return (uint16_t(p[0]) << 8) | p[1];
}

void toHex(const uint8_t *data, size_t size, char *hex) {
  static const char digits[] = "0123456789ABCDEF";
  for (size_t i = 0; i < size; i++) {
    hex[2 * i] = digits[data[i] >> 4];
    hex[2 * i + 1] = digits[data[i] & 0x0F];
  }
  hex[2 * size] = '\0';
}

bool readInt(const char *&text, int &value, char delimiter) {
  char *end = nullptr;
  errno = 0;
  long parsed = strtol(text, &end, 10);
  if (end == text || *end != delimiter || errno == ERANGE ||
      parsed < INT_MIN || parsed > INT_MAX) return false;
  value = static_cast<int>(parsed);
  text = delimiter ? end + 1 : end;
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
  return readInt(p, frame.port, ':') && readInt(p, frame.rssi, ':') &&
         readInt(p, frame.snr, '\0') && frame.port >= 1 && frame.port <= 223;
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

DecodeResult decodeSnapshot(const RxFrame &frame, uint64_t establishmentId, Snapshot &snapshot) {
  if (frame.port != kDownlinkPort) return DecodeResult::WrongPort;
  if (frame.size != kSnapshotSize) return DecodeResult::WrongSize;
  const uint8_t *data = frame.data;
  if ((data[0] & 0xF0) != 0x20) return DecodeResult::WrongType;
  if (crc8(data, kSnapshotSize - 1) != data[kSnapshotSize - 1]) return DecodeResult::BadCrc;
  uint8_t status = data[0] & 0x0F;
  if (status > uint8_t(QueueStatus::Unavailable)) return DecodeResult::BadStatus;
  auto state = QueueStatus(status);
  bool served = state == QueueStatus::Served;
  bool waiting = state == QueueStatus::Waiting;
  uint16_t packed = readU16(data + 26);
  uint16_t timeout = served ? ((data[21] & 3) << 7) | (packed >> 9) : 0;
  uint16_t age = served ? packed & 0x1FF : 0;
  Snapshot value = {readU64(data + 1), readU64(data + 9), readU16(data + 17),
                    readU16(data + 19), served ? kUnknownWait : data[21], readU32(data + 22),
                    age, timeout, readU32(data + 28), state};
  if (value.establishmentId != establishmentId) return DecodeResult::OtherEstablishment;
  if (!value.establishmentId || value.establishmentId > INT64_MAX || value.entryId > INT64_MAX ||
      (!value.entryId && state != QueueStatus::Available && state != QueueStatus::Unavailable) ||
      (state == QueueStatus::Unavailable && value.entryId) || value.serverEpoch < kMinEpoch ||
      !value.nonce || (served && ((data[21] & 0xFC) != 0x80 || age >= timeout)) ||
      (!served && packed) || (waiting && (!value.position || value.position > value.groups)) ||
      (!waiting && (value.position || value.waitMinutes != kUnknownWait))) {
    return DecodeResult::BadFields;
  }
  snapshot = value;
  return DecodeResult::Ok;
}

void encodePresenceHex(uint64_t establishmentId, uint32_t nonce, uint8_t reason, char *hex) {
  uint8_t data[kPresenceSize];
  data[0] = 0x82 + reason;
  writeU32(data + 1, establishmentId >> 32);
  writeU32(data + 5, establishmentId);
  writeU32(data + 9, nonce);
  data[13] = crc8(data, 13);
  toHex(data, kPresenceSize, hex);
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
  toHex(data, kHelloSize, hex);
}

const char *decodeResultText(DecodeResult result) {
  switch (result) {
    case DecodeResult::Ok: return "ok";
    case DecodeResult::WrongSize: return "tamanho invalido";
    case DecodeResult::WrongType: return "tipo desconhecido";
    case DecodeResult::BadCrc: return "CRC invalido";
    case DecodeResult::BadStatus: return "status invalido";
    case DecodeResult::WrongPort: return "porta invalida";
    case DecodeResult::BadFields: return "campos incoerentes";
    case DecodeResult::OtherEstablishment: return "de outro estabelecimento";
  }
  return "?";
}

const char *statusText(QueueStatus status) {
  switch (status) {
    case QueueStatus::Waiting: return "AGUARDANDO";
    case QueueStatus::Served: return "SUA VEZ!";
    case QueueStatus::Cancelled: return "CANCELADO";
    case QueueStatus::Available: return "DISPONIVEL";
    case QueueStatus::Unavailable: return "INDISPONIVEL";
  }
  return "?";
}

}  // namespace pager
