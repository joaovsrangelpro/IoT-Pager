#include <cassert>
#include <cstdio>

#include "lora_modem.h"

uint32_t fakeMillis = UINT32_MAX - 1000;
Console Serial;

int frames = 0;
void onFrame(const pager::RxFrame &frame) {
  ++frames;
  assert(frame.port == 10 && frame.rssi == -82);
}

void receive(LoraModem &modem, HardwareSerial &uart, const std::string &text) {
  for (char value : text) uart.received.push_back(value);
  while (uart.available()) modem.loop();
}

int main() {
  using Phase = LoraModem::Phase;
  HardwareSerial uart;
  LoraModem modem;
  modem.begin(uart, 47, 48, onFrame, false);
  assert(uart.open && modem.phase() == Phase::Probing);
  receive(modem, uart, std::string(200, 'X') + "AT_OK\r\n");
  assert(modem.phase() == Phase::Probing && modem.invalidLines() == 1);
  fakeMillis += 1500;
  modem.loop();  // rollover during timeout
  fakeMillis += 1500;
  modem.loop();
  fakeMillis += 1500;
  modem.loop();
  assert(modem.phase() == Phase::NoModem && !uart.open);

  modem.begin(uart, 47, 48, onFrame, false);
  receive(modem, uart, "AT_OK\r\n1234567890ABCDEF\r\n");
  assert(modem.phase() == Phase::Identified && modem.hasDevEui());
  assert(uart.sent.find("AT+JOIN") == std::string::npos);
  assert(!modem.sendHex(10, "00"));

  modem.end();
  modem.begin(uart, 47, 48, onFrame, true);
  receive(modem, uart, "AT_OK\r\n1234567890ABCDEF\r\nA\r\nAT_OK\r\n");
  assert(modem.phase() == Phase::CheckingClass);
  assert(uart.sent.find("AT+CLASS=C\r\nAT+CLASS=?\r\n") != std::string::npos);
  receive(modem, uart, "C\r\n0\r\n");
  assert(modem.phase() == Phase::Joining);
  receive(modem, uart, "AT_JOIN_OK\r\n");
  assert(modem.phase() == Phase::Joined);
  assert(!modem.sendHex(10, std::string(150, '0').c_str()));
  assert(modem.sendHex(10, "00"));
  assert(!modem.sendHex(10, "00"));
  receive(modem, uart, "RX:AA:10:-82:5\r\nRX:GG:10:-82:5\r\nAT_NO_NETWORK_JOINED\r\n");
  assert(frames == 1 && modem.invalidLines() == 2 && modem.phase() == Phase::JoinBackoff);
  fakeMillis += 30000;
  modem.loop();
  assert(modem.phase() == Phase::CheckingClass);
  fakeMillis += 1500;
  modem.loop();
  assert(modem.phase() == Phase::JoinBackoff);  // classe não confirmada, não transmite
  std::puts("UART simulada: ausência, limites, diagnóstico sem rádio, classe C, join, RX e recuperação passaram.");
}
