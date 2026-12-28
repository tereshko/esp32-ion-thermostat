#pragma once
#include <algorithm>
#include <cstdint>
#include <string>

constexpr int ASYNC_WRITE_FLAG_COPY = 1;
struct AsyncClient {
  using Event = void (*)(void *, AsyncClient *);
  inline static int live = 0;
  inline static int closed = 0;
  AsyncClient() { ++live; }
  ~AsyncClient() { --live; }
  uint32_t getRemoteAddress() const { return 0; }
  uint16_t remotePort() const { return 23; }
  void *pcb() { return connected ? this : nullptr; }
  void close() { ++closed; connected = false; }
  void onDisconnect(Event fn, void *arg) { disconnect = fn; disconnect_arg = arg; }
  void onPoll(Event fn, void *arg) { poll = fn; poll_arg = arg; }
  void onData(void (*fn)(void *, AsyncClient *, void *, size_t), void *arg) {
    receive = fn;
    receive_arg = arg;
  }
  void onError(void (*)(void *, AsyncClient *, int8_t), void *) {}
  void onTimeout(void (*)(void *, AsyncClient *, uint32_t), void *) {}
  void finish() { disconnect(disconnect_arg, this); }
  void tick() { poll(poll_arg, this); }
  size_t space() const { return room; }
  size_t add(const char *data, size_t len, int) {
    len = std::min(len, room);
    sent.append(data, len);
    room -= len;
    return len;
  }
  bool send() { return send_ok; }
  bool connected = true, send_ok = true;
  size_t room = 0;
  std::string sent;
  Event disconnect = nullptr, poll = nullptr;
  void *disconnect_arg = nullptr, *poll_arg = nullptr;
  void (*receive)(void *, AsyncClient *, void *, size_t) = nullptr;
  void *receive_arg = nullptr;
};
struct AsyncServer {
  explicit AsyncServer(uint16_t) {}
  void onClient(AsyncClient::Event, void *) {}
  void begin() {}
};
