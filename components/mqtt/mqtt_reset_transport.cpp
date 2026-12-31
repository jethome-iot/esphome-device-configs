// JetHome: not upstream's. See mqtt_reset_transport.h (#378).
#include "mqtt_reset_transport.h"

#ifdef USE_MQTT
#ifdef USE_ESP32

#include <cerrno>
#include <cstring>
#include <esp_transport_tcp.h>
#include <lwip/sockets.h>
#include "esphome/core/log.h"

namespace esphome::mqtt {

ESPHOME_LOG_TAG(TAG, "mqtt");

// esp-mqtt's own TCP transport has this default port; ESPHome always passes one
static constexpr int MQTT_TCP_DEFAULT_PORT = 1883;

// The transport create() made that no client has taken yet, until settle(). Only the loop task
// makes and destroys the client, so this needs no lock.
static esp_transport_handle_t pending = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static esp_transport_handle_t inner_of(esp_transport_handle_t t) {
  return static_cast<esp_transport_handle_t>(esp_transport_get_context_data(t));
}

// esp-mqtt reads a failure's errno from the transport it holds, which the wrapper has no store
// for, so its error line says -1: the socket's own errno is logged here instead
static int logged(esp_transport_handle_t inner, const char *what, int ret) {
  if (ret < 0) {
    const int err = esp_transport_get_errno(inner);
    ESP_LOGW(TAG, "Socket %s failed: errno %d (%s)", what, err, strerror(err));
  }
  return ret;
}

// SO_LINGER is set as soon as the TCP connection is up, before the client writes its CONNECT
static int reset_connect(esp_transport_handle_t t, const char *host, int port, int timeout_ms) {
  esp_transport_handle_t inner = inner_of(t);
  const int ret = logged(inner, "connect", esp_transport_connect(inner, host, port, timeout_ms));
  if (ret == 0) {
    const int fd = esp_transport_get_socket(inner);
    const struct linger reset = {.l_onoff = 1, .l_linger = 0};
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset)) != 0)
      ESP_LOGW(TAG, "The connection will not close with a reset (socket %d, errno %d)", fd, errno);
  }
  return ret;
}

static int reset_read(esp_transport_handle_t t, char *buffer, int len, int timeout_ms) {
  esp_transport_handle_t inner = inner_of(t);
  return logged(inner, "read", esp_transport_read(inner, buffer, len, timeout_ms));
}

static int reset_write(esp_transport_handle_t t, const char *buffer, int len, int timeout_ms) {
  esp_transport_handle_t inner = inner_of(t);
  return logged(inner, "write", esp_transport_write(inner, buffer, len, timeout_ms));
}

static int reset_close(esp_transport_handle_t t) { return esp_transport_close(inner_of(t)); }

static int reset_poll_read(esp_transport_handle_t t, int timeout_ms) {
  esp_transport_handle_t inner = inner_of(t);
  return logged(inner, "poll", esp_transport_poll_read(inner, timeout_ms));
}

static int reset_poll_write(esp_transport_handle_t t, int timeout_ms) {
  esp_transport_handle_t inner = inner_of(t);
  return logged(inner, "poll", esp_transport_poll_write(inner, timeout_ms));
}

// esp_transport_destroy() of the wrapper calls this, then frees the wrapper itself
static int reset_destroy(esp_transport_handle_t t) {
  if (t == pending)
    pending = nullptr;
  return esp_transport_destroy(inner_of(t));
}

esp_transport_handle_t reset_transport_create() {
  esp_transport_handle_t inner = esp_transport_tcp_init();
  esp_transport_handle_t outer = inner != nullptr ? esp_transport_init() : nullptr;
  if (outer == nullptr) {
    esp_transport_destroy(inner);
    ESP_LOGW(TAG, "No memory for the transport that closes with a reset");
    return nullptr;
  }
  esp_transport_set_default_port(outer, MQTT_TCP_DEFAULT_PORT);
  esp_transport_set_context_data(outer, inner);
  esp_transport_set_func(outer, reset_connect, reset_read, reset_write, reset_close, reset_poll_read, reset_poll_write,
                         reset_destroy);
  pending = outer;
  return outer;
}

void reset_transport_settle(bool client_made) {
  if (!client_made && pending != nullptr)
    esp_transport_destroy(pending);  // reset_destroy() clears it
  pending = nullptr;
}

}  // namespace esphome::mqtt

#endif  // USE_ESP32
#endif  // USE_MQTT
