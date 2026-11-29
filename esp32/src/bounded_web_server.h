#pragma once

#include <WebServer.h>
#include <memory>
#include <new>

#include "pager_http.h"

// O parser do Arduino 3.3.0 dimensiona o corpo pelo available(). Entregue
// somente uma requisição validada, com o tamanho declarado, pelo mesmo Stream.
class BoundedWebServer : public WebServer {
 public:
  using WebServer::WebServer;

  void stop() {
    closeClient();
    WebServer::stop();
  }

  void handleClient() override {
    if (_currentClient.fd() < 0) {
      _currentClient = _server.accept();
      if (_currentClient.fd() < 0) return;
      _statusChange = millis();
      _currentClient.setTimeout(500);
      buffer_.reset(new (std::nothrow) char[kCapacity]);
      if (!buffer_) {
        closeClient();
        return;
      }
    }
    if (millis() - _statusChange >= 2000) {
      closeClient();
      return;
    }

    size_t limit = requestBytes_ ? requestBytes_ : pager::kHttpHeaders;
    int count = _currentClient.read(reinterpret_cast<uint8_t *>(buffer_.get() + used_), limit - used_);
    if (count > 0) used_ += count;
    if (!requestBytes_) {
      auto state = pager::inspectRequest(buffer_.get(), used_, requestBytes_);
      if (state == pager::RequestState::Incomplete) return;
      if (state != pager::RequestState::Accepted) {
        sendClientError(state);
        return;
      }
    }
    if (used_ < requestBytes_) return;

    BufferedRequest request(buffer_.get(), requestBytes_);
    if (_parseRequest(request)) {
      _contentLength = CONTENT_LENGTH_NOT_SET;
      _responseCode = 0;
      _clearResponseHeaders();
      _handleRequest();
    }
    closeClient();
  }

 private:
  static constexpr size_t kCapacity = pager::kHttpHeaders + pager::kHttpBody;

  class BufferedRequest : public NetworkClient {
   public:
    BufferedRequest(const char *data, size_t length) : cursor_(data), remaining_(length) {
      setTimeout(1);
    }
    int available() override { return int(remaining_); }
    int read() override {
      if (!remaining_) return -1;
      --remaining_;
      return static_cast<unsigned char>(*cursor_++);
    }
    size_t readBytes(char *dest, size_t length) override {
      size_t copied = std::min(length, remaining_);
      memcpy(dest, cursor_, copied);
      cursor_ += copied;
      remaining_ -= copied;
      return copied;
    }

   private:
    const char *cursor_;
    size_t remaining_;
  };

  void sendClientError(pager::RequestState state) {
    const char *response = state == pager::RequestState::TooLarge
        ? "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"
        : "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    _currentClient.write(reinterpret_cast<const uint8_t *>(response), strlen(response));
    closeClient();
  }

  void closeClient() {
    if (_currentClient.fd() >= 0) _currentClient.stop();
    _currentClient = NetworkClient();
    buffer_.reset();
    used_ = requestBytes_ = 0;
    delete[] _currentArgs;
    _currentArgs = nullptr;
    _currentArgCount = 0;
    _currentUri = String();
    _hostHeader = String();
    // Arduino 3.3.0 requer a lista de cabeçalhos registrada por begin().
    // Limpa os valores deste cliente sem destruir a lista para o próximo POST.
    for (auto *header = _currentHeaders; header; header = header->next) {
      header->value = String();
    }
    _clearResponseHeaders();
  }

  std::unique_ptr<char[]> buffer_;
  size_t used_ = 0;
  size_t requestBytes_ = 0;
};
