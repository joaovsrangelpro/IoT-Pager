#pragma once

#include <stddef.h>
#include <strings.h>

namespace pager {

constexpr size_t kHttpHeaders = 2048;
constexpr size_t kHttpBody = 1152;

enum class RequestState { Incomplete, Accepted, Invalid, TooLarge };

// Apenas o que a interface do pager serve: GET e POST de formulários,
// sem upload, transferência fragmentada ou pipeline.
inline RequestState inspectRequest(const char *data, size_t size, size_t &requestBytes) {
  size_t start = 0;
  size_t contentLength = 0;
  bool hasLength = false;
  bool form = false;
  bool post = false;
  for (size_t i = 0; i < size; ++i) {
    if (data[i] == '\r' && i + 1 < size && data[i + 1] != '\n') return RequestState::Invalid;
    if (data[i] == '\n' && (!i || data[i - 1] != '\r')) return RequestState::Invalid;
    if (data[i] == '\0') return RequestState::Invalid;
    if (data[i] != '\n') continue;
    size_t length = i - start - 1;
    const char *line = data + start;
    if (!start) {
      if (length >= 5 && strncasecmp(line, "POST ", 5) == 0) post = true;
      else if (length < 4 || strncasecmp(line, "GET ", 4) != 0) return RequestState::Invalid;
    } else if (!length) {
      if (contentLength && (!post || !form)) return RequestState::Invalid;
      requestBytes = i + 1 + contentLength;
      return RequestState::Accepted;
    } else {
      size_t colon = 0;
      while (colon < length && line[colon] != ':') ++colon;
      if (colon == length || line[0] == ' ' || line[0] == '\t') return RequestState::Invalid;
      for (size_t j = 0; j < colon; ++j) {
        if (line[j] <= ' ') return RequestState::Invalid;
      }
      size_t value = colon + 1;
      while (value < length && (line[value] == ' ' || line[value] == '\t')) ++value;
      if (colon == 17 && strncasecmp(line, "Transfer-Encoding", 17) == 0) {
        return RequestState::Invalid;
      }
      if (colon == 14 && strncasecmp(line, "Content-Length", 14) == 0) {
        if (hasLength || value == length) return RequestState::Invalid;
        hasLength = true;
        for (; value < length; ++value) {
          if (line[value] < '0' || line[value] > '9') return RequestState::Invalid;
          contentLength = contentLength * 10 + line[value] - '0';
          if (contentLength > kHttpBody) return RequestState::TooLarge;
        }
      } else if (colon == 12 && strncasecmp(line, "Content-Type", 12) == 0) {
        constexpr char expected[] = "application/x-www-form-urlencoded";
        if (form || length - value < sizeof(expected) - 1 ||
            strncasecmp(line + value, expected, sizeof(expected) - 1) != 0) {
          return RequestState::Invalid;
        }
        form = true;
      }
    }
    start = i + 1;
  }
  return size == kHttpHeaders ? RequestState::TooLarge : RequestState::Incomplete;
}

}  // namespace pager
