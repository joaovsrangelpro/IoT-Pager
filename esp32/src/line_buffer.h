#pragma once

#include <stddef.h>

enum class LineResult { Pending, Ready, Discarded };

// Uma linha inválida é descartada inteira, incluindo qualquer sufixo válido.
template <size_t Capacity>
class LineBuffer {
 public:
  LineResult feed(char c) {
    if (c == '\r' || c == '\n') {
      bool rejected = overflow_;
      bool ready = length_ && !rejected;
      if (ready) bytes_[length_] = '\0';
      reset();
      return rejected ? LineResult::Discarded : ready ? LineResult::Ready : LineResult::Pending;
    }
    if (!overflow_ && c && length_ < Capacity - 1) bytes_[length_++] = c;
    else overflow_ = true;
    return LineResult::Pending;
  }
  char *data() { return bytes_; }
  void reset() { length_ = 0; overflow_ = false; }

 private:
  char bytes_[Capacity];
  size_t length_ = 0;
  bool overflow_ = false;
};
