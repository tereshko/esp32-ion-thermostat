#pragma once

#include "Arduino.h"
#include <functional>
#include <map>
#include <utility>

enum HTTPMethod { HTTP_GET, HTTP_POST };
enum HTTPUploadStatus { UPLOAD_FILE_START, UPLOAD_FILE_WRITE, UPLOAD_FILE_END, UPLOAD_FILE_ABORTED };
struct HTTPUpload {
  HTTPUploadStatus status;
  size_t currentSize;
  uint8_t buf[1436];
};

struct WebServer {
  using Handler = std::function<void()>;
  inline static WebServer *instance = nullptr;
  std::map<std::string, std::string> headers;
  HTTPUpload packet{};
  Handler receive_chunk;
  Handler finish_request;
  Handler next_client;
  int response = 0;
  bool listening = false;

  explicit WebServer(uint16_t) { instance = this; }
  String header(const char *name) const {
    const auto entry = headers.find(name);
    return entry == headers.end() ? "" : entry->second;
  }
  HTTPUpload &upload() { return packet; }
  void on(const char *, HTTPMethod, Handler) {}
  void on(const char *path, HTTPMethod method, Handler finish, Handler receive) {
    if (method == HTTP_POST && std::string(path) == "/firmware") {
      finish_request = std::move(finish);
      receive_chunk = std::move(receive);
    }
  }
  void collectHeaders(const char **, size_t) {}
  void sendHeader(const char *, const char *) {}
  void send_P(int, const char *, const char *) {}
  void send(int status, const char *, const char *) { response = status; }
  void begin() { listening = true; }
  void stop() { listening = false; }
  void handleClient() {
    auto client = std::exchange(next_client, {});
    if (client) client();
  }
};
