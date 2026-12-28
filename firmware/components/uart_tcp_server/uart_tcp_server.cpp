#include "uart_tcp_server.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cstdio>

namespace esphome::uart_tcp_server {

static const uint32_t DROP_LOG_INTERVAL_MS = 10000;
// A client with queued bytes that takes none for this long does not hold
// back writers that wait for room.
static const uint32_t STALLED_MS = 2000;

void UARTTCPServerComponent::setup() {
  clients_ = std::make_unique<ClientState[]>(max_clients_);
  for (size_t i = 0; i < max_clients_; i++)
    clients_[i].server = this;
  if (!rx_ring_.allocate(rx_buffer_size_)) {
    ESP_LOGE(TAG, "'%s' no memory for the RX buffer", name_.c_str());
    mark_failed();
    return;
  }

  tcp_server_ = new AsyncServer(port_);
  tcp_server_->onClient(
      [](void *arg, AsyncClient *client) {
        static_cast<UARTTCPServerComponent *>(arg)->accept_client_(client);
      },
      this);
  tcp_server_->begin();

  ESP_LOGI(TAG, "'%s' listening on port %u (max_clients=%u, mode=%s)", name_.c_str(), port_,
           (unsigned) max_clients_, client_mode_ == CLIENT_MODE_FANOUT ? "fanout" : "exclusive");
}

size_t UARTTCPServerComponent::active_clients_() const {
  size_t active = 0;
  for (size_t i = 0; i < max_clients_; i++)
    if (clients_[i].active())
      active++;
  return active;
}

// ---- async_tcp task ----

// AsyncTCP never deletes an accepted client; its owner has to. close() also
// removes the events still queued for the client, so nothing can reach the
// object after the delete. Clearing the callback first keeps close() from
// re-entering onDisconnect.
void UARTTCPServerComponent::discard_(AsyncClient *client) {
  client->onDisconnect(nullptr, nullptr);
  client->close();
  delete client;
}

void UARTTCPServerComponent::release_client_(ClientState *cs, const char *reason) {
  AsyncClient *client;
  char peer[sizeof(cs->peer)];
  {
    LockGuard guard(mutex_);
    client = cs->client;
    if (client == nullptr)
      return;
    // From here on the main loop no longer sees the client.
    cs->client = nullptr;
    cs->close_requested = false;
    cs->tx_ring.release();
    std::copy(std::begin(cs->peer), std::end(cs->peer), peer);
  }
  discard_(client);
  ESP_LOGI(TAG, "'%s' client %s: %s", name_.c_str(), peer, reason);
}

// Release clients the main loop is done with, and clients whose connection
// is gone without an event (AsyncTCP drops the event if it cannot allocate
// one). Runs on every poll of any client and before each accept.
void UARTTCPServerComponent::sweep_clients_() {
  for (size_t i = 0; i < max_clients_; i++) {
    ClientState *cs = &clients_[i];
    bool requested, lost;
    {
      LockGuard guard(mutex_);
      requested = cs->close_requested;
      lost = cs->client != nullptr && cs->client->pcb() == nullptr;
    }
    if (requested)
      release_client_(cs, "closed after idle timeout");
    else if (lost)
      release_client_(cs, "connection lost");
  }
}

void UARTTCPServerComponent::accept_client_(AsyncClient *client) {
  sweep_clients_();
  if (client_mode_ == CLIENT_MODE_EXCLUSIVE) {
    for (size_t i = 0; i < max_clients_; i++)
      release_client_(&clients_[i], "replaced by a new client");
  }

  const uint32_t addr = client->getRemoteAddress();
  char peer[sizeof(ClientState::peer)];
  snprintf(peer, sizeof(peer), "%u.%u.%u.%u:%u", (unsigned) (addr & 0xFF), (unsigned) ((addr >> 8) & 0xFF),
           (unsigned) ((addr >> 16) & 0xFF), (unsigned) ((addr >> 24) & 0xFF), (unsigned) client->remotePort());

  ClientState *slot = nullptr;
  bool no_memory = false;
  size_t active = 0;
  {
    LockGuard guard(mutex_);
    for (size_t i = 0; i < max_clients_ && slot == nullptr; i++)
      if (clients_[i].client == nullptr)
        slot = &clients_[i];
    if (slot != nullptr && !slot->tx_ring.allocate(tx_buffer_size_)) {
      slot = nullptr;
      no_memory = true;
    }
    if (slot != nullptr) {
      slot->client = client;
      slot->close_requested = false;
      slot->last_activity_time = millis();
      std::copy(std::begin(peer), std::end(peer), slot->peer);
      clients_accepted_++;
      active = active_clients_();
    } else {
      clients_rejected_++;
    }
  }
  if (slot == nullptr) {
    discard_(client);
    ESP_LOGW(TAG, "'%s' refused client %s: %s", name_.c_str(), peer,
             no_memory ? "out of memory" : "max_clients reached");
    return;
  }

  client->onData(
      [](void *arg, AsyncClient *c, void *data, size_t len) {
        auto *cs = static_cast<ClientState *>(arg);
        auto *server = cs->server;
        LockGuard guard(server->mutex_);
        ByteRing &rx = server->rx_ring_;
        auto *bytes = static_cast<const uint8_t *>(data);
        // On overflow the oldest bytes give way.
        if (len > rx.capacity()) {
          bytes += len - rx.capacity();
          len = rx.capacity();
        }
        if (len > rx.free_space())
          rx.consume(len - rx.free_space());
        rx.write(bytes, len);
        cs->last_activity_time = millis();
      },
      slot);
  // AsyncTCP calls onDisconnect after onError as well, so the release
  // happens in one place.
  client->onDisconnect(
      [](void *arg, AsyncClient *c) {
        auto *cs = static_cast<ClientState *>(arg);
        cs->server->release_client_(cs, "disconnected");
      },
      slot);
  client->onError(
      [](void *arg, AsyncClient *c, int8_t error) {
        auto *cs = static_cast<ClientState *>(arg);
        ESP_LOGW(TAG, "'%s' client error %d", cs->server->name_.c_str(), error);
      },
      slot);
  // Once an ACK is overdue AsyncTCP reports polls through onTimeout only.
  client->onPoll(
      [](void *arg, AsyncClient *c) { static_cast<ClientState *>(arg)->server->sweep_clients_(); }, slot);
  client->onTimeout(
      [](void *arg, AsyncClient *c, uint32_t time) {
        static_cast<ClientState *>(arg)->server->sweep_clients_();
      },
      slot);

  const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  ESP_LOGI(TAG, "'%s' client connected %s (%u/%u), heap %u free, %u largest", name_.c_str(), peer,
           (unsigned) active, (unsigned) max_clients_, (unsigned) heap_caps_get_free_size(caps),
           (unsigned) heap_caps_get_largest_free_block(caps));
}

// ---- Main loop ----

// Hand bytes to the TCP send buffer. Returns the count it took.
size_t UARTTCPServerComponent::send_(ClientState *cs, const uint8_t *data, size_t len) {
  // COPY: the caller's buffer is transient, so lwIP must duplicate it. add()
  // and send() apart: write() reports 0 when only the send step failed, and
  // the bytes lwIP already holds would then go out twice.
  size_t sent = cs->client->add((const char *) data, len, ASYNC_WRITE_FLAG_COPY);
  // A client that stops ACKing never gets here, so the idle check reaps it.
  if (sent > 0) {
    cs->client->send();
    cs->last_activity_time = millis();
  }
  return sent;
}

// Push queued bytes as send-buffer space opens. ACKs free more across later
// loops, so this never spins.
void UARTTCPServerComponent::drain_tx_(ClientState *cs) {
  uint8_t tmp[512];
  while (cs->tx_ring.available() > 0) {
    size_t n = std::min(cs->client->space(), sizeof(tmp));
    n = cs->tx_ring.peek(tmp, n);
    if (n == 0)
      return;
    size_t sent = send_(cs, tmp, n);
    cs->tx_ring.consume(sent);
    if (sent < n)
      return;
  }
}

void UARTTCPServerComponent::loop() {
  {
    LockGuard guard(mutex_);
    const uint32_t now = millis();
    for (size_t i = 0; i < max_clients_; i++) {
      ClientState *cs = &clients_[i];
      if (!cs->active())
        continue;
      drain_tx_(cs);
      // No traffic in either direction for this long disconnects the client.
      // Queued but undelivered bytes do not reset the timer. Signed: the
      // async_tcp task may have stamped the slot just after `now`.
      if (idle_timeout_ms_ > 0 && (int32_t) (now - cs->last_activity_time) > (int32_t) idle_timeout_ms_)
        cs->close_requested = true;
    }
  }

  if (tx_dropped_ != tx_dropped_logged_ && millis() - last_drop_log_ms_ > DROP_LOG_INTERVAL_MS) {
    ESP_LOGW(TAG, "'%s' slow client: %u bytes dropped total", name_.c_str(), (unsigned) tx_dropped_);
    tx_dropped_logged_ = tx_dropped_;
    last_drop_log_ms_ = millis();
  }
}

void UARTTCPServerComponent::dump_config() {
  size_t active;
  uint32_t accepted, rejected;
  {
    LockGuard guard(mutex_);
    active = active_clients_();
    accepted = clients_accepted_;
    rejected = clients_rejected_;
  }
  ESP_LOGCONFIG(TAG, "UART TCP Server '%s':", name_.c_str());
  ESP_LOGCONFIG(TAG, "  Port: %u", port_);
  ESP_LOGCONFIG(TAG, "  Max clients: %u", (unsigned) max_clients_);
  ESP_LOGCONFIG(TAG, "  Client mode: %s", client_mode_ == CLIENT_MODE_FANOUT ? "fanout" : "exclusive");
  ESP_LOGCONFIG(TAG, "  RX buffer: %u bytes shared", (unsigned) rx_buffer_size_);
  ESP_LOGCONFIG(TAG, "  TX buffer: %u bytes/client", (unsigned) tx_buffer_size_);
  if (idle_timeout_ms_ > 0)
    ESP_LOGCONFIG(TAG, "  Idle timeout: %ums (silence in either direction)", (unsigned) idle_timeout_ms_);
  else
    ESP_LOGCONFIG(TAG, "  Idle timeout: disabled");
  ESP_LOGCONFIG(TAG, "  Active clients: %u", (unsigned) active);
  ESP_LOGCONFIG(TAG, "  Lifetime: accepted=%u rejected=%u tx_dropped=%u", (unsigned) accepted,
                (unsigned) rejected, (unsigned) tx_dropped_);
}

// ---- UARTComponent overrides ----

void UARTTCPServerComponent::write_array(const uint8_t *data, size_t len) {
  LockGuard guard(mutex_);
  for (size_t i = 0; i < max_clients_; i++) {
    ClientState *cs = &clients_[i];
    if (!cs->active())
      continue;
    // Straight to the TCP send buffer when there is no backlog; the rest is
    // queued and drained from loop(), so this never blocks.
    size_t taken = 0;
    if (cs->tx_ring.available() == 0) {
      taken = send_(cs, data, len);
    } else if (len > cs->tx_ring.free_space()) {
      // The client is slower than the stream: drop the whole write rather
      // than block, evict queued bytes or cut a line in half.
      tx_dropped_ += len;
      continue;
    }
    taken += cs->tx_ring.write(data + taken, len - taken);
    tx_dropped_ += len - taken;  // only a write larger than the whole ring
  }
}

size_t UARTTCPServerComponent::available_for_write() {
  LockGuard guard(mutex_);
  const uint32_t now = millis();
  size_t room = SIZE_MAX, stalled_room = SIZE_MAX;
  for (size_t i = 0; i < max_clients_; i++) {
    ClientState *cs = &clients_[i];
    if (!cs->active())
      continue;
    // Signed for the same reason as the idle check.
    const bool stalled =
        cs->tx_ring.available() > 0 && (int32_t) (now - cs->last_activity_time) > (int32_t) STALLED_MS;
    size_t &least = stalled ? stalled_room : room;
    least = std::min(least, cs->tx_ring.free_space());
  }
  // With nobody else to serve, the stalled clients do count.
  return room != SIZE_MAX ? room : stalled_room;
}

size_t UARTTCPServerComponent::available() {
  LockGuard guard(mutex_);
  return rx_ring_.available();
}

bool UARTTCPServerComponent::read_array(uint8_t *data, size_t len) {
  LockGuard guard(mutex_);
  return rx_ring_.read(data, len) == len;
}

bool UARTTCPServerComponent::peek_byte(uint8_t *data) {
  LockGuard guard(mutex_);
  return rx_ring_.peek(data, 1) == 1;
}

uart::UARTFlushResult UARTTCPServerComponent::flush() {
  // TCP is full-duplex. No hardware FIFO to drain.
  return uart::UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS;
}

}  // namespace esphome::uart_tcp_server
