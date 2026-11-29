#pragma once

#include <stdint.h>
#include <cstring>
#include <deque>
#include <string>

using std::size_t;
constexpr int SERIAL_8N1 = 0;
extern uint32_t fakeMillis;
inline uint32_t millis() { return fakeMillis; }

#ifndef __APPLE__
inline size_t strlcpy(char *destination, const char *source, size_t capacity) {
  auto length = std::strlen(source);
  if (capacity) {
    auto copied = length < capacity ? length : capacity - 1;
    std::memcpy(destination, source, copied);
    destination[copied] = '\0';
  }
  return length;
}
#endif

struct Console {
  template <typename... Args>
  void printf(const char *, Args...) {}
  void println(const char *) {}
};
extern Console Serial;

struct HardwareSerial {
  bool open = false;
  std::string sent;
  std::deque<char> received;
  void begin(int baud, int, int, int) { open = baud == 9600; }
  void end() { open = false; received.clear(); }
  int available() const { return open && !received.empty(); }
  int read() {
    auto c = received.front();
    received.pop_front();
    return static_cast<unsigned char>(c);
  }
  void print(const char *text) { sent += text; }
};
