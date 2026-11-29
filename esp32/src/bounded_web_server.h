#pragma once

#include <WebServer.h>
#include <lwip/sockets.h>

#include "pager_http.h"

// A versão Arduino instalada dimensiona os buffers durante _parseRequest.
// A verificação vem antes dessa chamada, sem consumir o fluxo TCP.
class BoundedWebServer : public WebServer {
 public:
  using WebServer::WebServer;

  void stop() {
    closeClient();
    WebServer::stop();
  }

  void handleClient() override {
    if (!_currentClient) {
      _currentClient = _server.accept();
      if (!_currentClient) return;
      _statusChange = millis();
      _currentClient.setTimeout(500);
    }
    if (millis() - _statusChange >= 2000) {
      closeClient();
      return;
    }
    size_t bytes = 0;
    auto state = inspect(bytes);
    if (state == pager::RequestState::Incomplete) return;
    if (state == pager::RequestState::Accepted && _currentClient.available() < int(bytes)) return;
    if (state == pager::RequestState::Accepted) {
      if (_parseRequest(_currentClient)) {
        _contentLength = CONTENT_LENGTH_NOT_SET;
        _responseCode = 0;
        _clearResponseHeaders();
        _handleRequest();
      }
    } else {
      const char *response = state == pager::RequestState::TooLarge
          ? "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"
          : "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
      _currentClient.write(reinterpret_cast<const uint8_t *>(response), strlen(response));
    }
    closeClient();
  }

 private:
  __attribute__((noinline)) pager::RequestState inspect(size_t &bytes) {
    char headers[pager::kHttpHeaders];
    int received = recv(_currentClient.fd(), headers, sizeof(headers), MSG_PEEK | MSG_DONTWAIT);
    return received > 0 ? pager::inspectRequest(headers, received, bytes)
                        : pager::RequestState::Incomplete;
  }

  void closeClient() {
    if (_currentClient) _currentClient.stop();
    _currentClient = NetworkClient();
    delete[] _currentArgs;
    _currentArgs = nullptr;
    _currentArgCount = 0;
    _currentUri = String();
    _hostHeader = String();
    _clearRequestHeaders();
    _clearResponseHeaders();
  }
};
