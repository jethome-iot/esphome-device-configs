#include "web_device_dashboard.h"
#include <ArduinoJson.h>
#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstring>
#include <limits>
#include "dashboard_index.h"
#include "esphome/components/chunk_writer/chunk_writer.h"
#include "esphome/components/json/json_util.h"
#include "esphome/core/alloc_helpers.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "esphome/core/version.h"
#ifdef USE_NETWORK
#include "esphome/components/network/util.h"
#endif
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_ETHERNET
#include "esphome/components/ethernet/ethernet_component.h"
#endif
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_CONFIG_JSON
#include "esphome/components/config_json/config_json.h"
#endif
#ifdef USE_WEB_AUTH
#include "esphome/components/web_auth/web_auth.h"
#endif
#ifdef USE_ESP32
#include <esp_netif.h>
#include <esp_system.h>
#ifdef USE_WEB_DEVICE_DASHBOARD_BOARD_INFO
#include <esp_efuse.h>
#include <esp_efuse_table.h>
#endif
#endif

namespace esphome::web_device_dashboard {

static const char *const TAG = "web_device_dashboard";
static const char *const API_PREFIX = "/api/device/";
static const size_t API_PREFIX_LEN = 12;
// A settings record is a few hundred bytes; nothing this API takes comes close.
static const size_t MAX_BODY_BYTES = 4096;
// The tail of the pretty MAC a confirmation has to carry: "DD:EE:FF", three octets.
static const size_t CONFIRM_TOKEN_LEN = 8;

// clang-format off
static const Route ROUTES[] = {
    {"info", RouteId::INFO, true, false},
    {"status", RouteId::STATUS, true, false},
    {"network", RouteId::NETWORK, true, false},
#ifdef USE_WEB_AUTH
    {"auth", RouteId::AUTH, true, true},
#endif
#ifdef USE_MQTT_CONFIG
    {"mqtt", RouteId::MQTT, true, true},
#endif
#ifdef USE_MQTT_SUBSCRIPTIONS
    {"mqtt/subscriptions", RouteId::MQTT_SUBSCRIPTIONS, true, true},
#endif
    {"capabilities", RouteId::CAPABILITIES, true, false},
    {"system/reboot", RouteId::SYSTEM_REBOOT, false, true},
    {"system/factory-reset", RouteId::SYSTEM_FACTORY_RESET, false, true},
    {"system/rollback", RouteId::SYSTEM_ROLLBACK, false, true},
#ifdef USE_WEB_DEVICE_DASHBOARD_FORGET_API_KEY
    {"system/forget-api-key", RouteId::SYSTEM_FORGET_API_KEY, false, true},
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS
    {"temperature-slots", RouteId::TEMPERATURE_SLOTS, true, false},
    {"temperature-slots/forget", RouteId::TEMPERATURE_SLOTS_FORGET, false, true},
    {"temperature-slots/assign", RouteId::TEMPERATURE_SLOTS_ASSIGN, false, true},
    {"temperature-slots/offset", RouteId::TEMPERATURE_SLOTS_OFFSET, false, true},
    {"temperature-slots/label", RouteId::TEMPERATURE_SLOTS_LABEL, false, true},
#endif
#ifdef USE_CONFIG_JSON
    {"entities", RouteId::ENTITIES, true, false},
    {"entity-settings", RouteId::ENTITY_SETTINGS, true, true},
    {"entity-settings-meta", RouteId::ENTITY_SETTINGS_META, true, false},
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_TIMEZONE
    {"time", RouteId::TIME, true, true},
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS
    {"virtual-inputs", RouteId::VIRTUAL_INPUTS, true, false},
    {"virtual-inputs/save", RouteId::VIRTUAL_INPUTS_SAVE, false, true},
    {"virtual-inputs/delete", RouteId::VIRTUAL_INPUTS_DELETE, false, true},
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_METER
    {"meter", RouteId::METER, true, false},
    {"meter/save", RouteId::METER_SAVE, false, true},
    {"meter/reset", RouteId::METER_RESET, false, true},
#endif
};
// clang-format on

void WebDeviceDashboard::setup() {
  this->dispatcher_.capture_loop_task();
  this->base_->init();
  this->base_->add_handler(&this->guard_);
}

void WebDeviceDashboard::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Web Device Dashboard:\n"
                "  Page: / (v%s, %u bytes gzipped)\n"
                "  API: %s",
                INDEX_VERSION, static_cast<unsigned>(sizeof(INDEX_GZ)), API_PREFIX);
}

std::string WebDeviceDashboard::url_(AsyncWebServerRequest *request) const {
#ifdef USE_ESP32
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  return std::string(request->url_to(buf));
#else
  return request->url();
#endif
}

const Route *WebDeviceDashboard::route_for_(const std::string &url) const {
  if (!url.starts_with(API_PREFIX))
    return nullptr;
  const std::string tail = url.substr(API_PREFIX_LEN);
  for (const Route &route : ROUTES) {
    if (tail == route.name)
      return &route;
  }
  return nullptr;
}

// Everything under the prefix, so an unknown route is this API's 404 and not web_server's.
bool WebDeviceDashboard::canHandle(AsyncWebServerRequest *request) const {
  const std::string url = this->url_(request);
  return url == "/" || url.starts_with(API_PREFIX);
}

void WebDeviceDashboard::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                    size_t total) {
  if (index == 0) {
    this->body_.clear();
    this->body_total_ = total;
    this->body_received_ = 0;
    this->body_too_large_ = total > MAX_BODY_BYTES;
  }
  this->body_received_ += len;
  if (this->body_too_large_)
    return;
  this->body_.append(reinterpret_cast<const char *>(data), len);
}

void WebDeviceDashboard::handleRequest(AsyncWebServerRequest *request) {
  const std::string url = this->url_(request);
  // Verbose, not debug: the page polls status and network every few seconds.
  ESP_LOGV(TAG, "%s", url.c_str());
  // The buffer is this request's only if it is complete and sized for it.
  if (this->body_total_ != request->contentLength() || this->body_received_ != this->body_total_)
    this->reset_body_();
  const Route *route = this->route_for_(url);
  if (url == "/") {
    if (request->method() == HTTP_GET) {
      this->handle_page_(request);
    } else {
      this->send_status_(request, "405 Method Not Allowed", "GET", R"({"success":false,"error":"Method not allowed"})");
    }
  } else if (route == nullptr) {
    this->send_error_(request, 404, "Not found");
  } else if (this->check_method_(request, *route)) {
    switch (route->id) {
      case RouteId::INFO:
        this->handle_info_(request);
        break;
      case RouteId::STATUS:
        this->handle_status_(request);
        break;
      case RouteId::NETWORK:
        this->handle_network_(request);
        break;
#ifdef USE_WEB_AUTH
      case RouteId::AUTH:
        if (request->method() == HTTP_POST) {
          this->handle_auth_set_(request);
        } else {
          this->handle_auth_get_(request);
        }
        break;
#endif
#ifdef USE_MQTT_CONFIG
      case RouteId::MQTT:
        if (request->method() == HTTP_POST) {
          this->handle_mqtt_set_(request);
        } else {
          this->handle_mqtt_get_(request);
        }
        break;
#endif
#ifdef USE_MQTT_SUBSCRIPTIONS
      case RouteId::MQTT_SUBSCRIPTIONS:
        if (request->method() == HTTP_POST) {
          this->handle_mqtt_subscriptions_set_(request);
        } else {
          this->handle_mqtt_subscriptions_get_(request);
        }
        break;
#endif
      case RouteId::CAPABILITIES:
        this->handle_capabilities_(request);
        break;
      case RouteId::SYSTEM_REBOOT:
        this->handle_reboot_(request);
        break;
      case RouteId::SYSTEM_FACTORY_RESET:
        this->handle_factory_reset_(request);
        break;
      case RouteId::SYSTEM_ROLLBACK:
        this->handle_rollback_(request);
        break;
#ifdef USE_WEB_DEVICE_DASHBOARD_FORGET_API_KEY
      case RouteId::SYSTEM_FORGET_API_KEY:
        this->handle_forget_api_key_(request);
        break;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS
      case RouteId::TEMPERATURE_SLOTS:
        this->handle_temperature_slots_(request);
        break;
      case RouteId::TEMPERATURE_SLOTS_FORGET:
        this->handle_temperature_slots_forget_(request);
        break;
      case RouteId::TEMPERATURE_SLOTS_ASSIGN:
        this->handle_temperature_slots_assign_(request);
        break;
      case RouteId::TEMPERATURE_SLOTS_OFFSET:
        this->handle_temperature_slots_offset_(request);
        break;
      case RouteId::TEMPERATURE_SLOTS_LABEL:
        this->handle_temperature_slots_label_(request);
        break;
#endif
#ifdef USE_CONFIG_JSON
      case RouteId::ENTITIES:
        this->handle_entities_(request);
        break;
      case RouteId::ENTITY_SETTINGS:
        if (request->method() == HTTP_POST) {
          this->handle_entity_settings_set_(request);
        } else {
          this->handle_entity_settings_get_(request);
        }
        break;
      case RouteId::ENTITY_SETTINGS_META:
        this->handle_entity_settings_meta_(request);
        break;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_TIMEZONE
      case RouteId::TIME:
        if (request->method() == HTTP_POST) {
          this->handle_time_set_(request);
        } else {
          this->handle_time_get_(request);
        }
        break;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS
      case RouteId::VIRTUAL_INPUTS:
        this->handle_virtual_inputs_(request);
        break;
      case RouteId::VIRTUAL_INPUTS_SAVE:
        this->handle_virtual_inputs_save_(request);
        break;
      case RouteId::VIRTUAL_INPUTS_DELETE:
        this->handle_virtual_inputs_delete_(request);
        break;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_METER
      case RouteId::METER:
        this->handle_meter_(request);
        break;
      case RouteId::METER_SAVE:
        this->handle_meter_save_(request);
        break;
      case RouteId::METER_RESET:
        this->handle_meter_reset_(request);
        break;
#endif
    }
  }
  this->reset_body_();
}

// Releases the buffer rather than keep a request's worth of heap between calls.
void WebDeviceDashboard::reset_body_() {
  std::string().swap(this->body_);
  this->body_total_ = 0;
  this->body_received_ = 0;
  this->body_too_large_ = false;
}

bool WebDeviceDashboard::check_method_(AsyncWebServerRequest *request, const Route &route) {
  const auto method = request->method();
  if ((method == HTTP_GET && route.get) || (method == HTTP_POST && route.post))
    return true;
  const char *allow = !route.post ? "GET" : route.get ? "GET, POST" : "POST";
  ESP_LOGW(TAG, "Refusing method %d on %s, allowed: %s", static_cast<int>(method), route.name, allow);
  this->send_status_(request, "405 Method Not Allowed", allow, R"({"success":false,"error":"Method not allowed"})");
  return false;
}

// web_server_idf knows a handful of codes and turns every other one into a 500; the ones it
// does not know are written out by hand, at the price of the server's default headers.
static const char *status_line(int code) {
  switch (code) {
    case 403:
      return "403 Forbidden";
    case 409:
      return "409 Conflict";
    case 413:
      return "413 Payload Too Large";
    case 415:
      return "415 Unsupported Media Type";
    case 503:
      return "503 Service Unavailable";
    default:
      return nullptr;
  }
}

void WebDeviceDashboard::send_error_(AsyncWebServerRequest *request, int code, const char *message) {
  auto body = json::build_json([message](JsonObject root) {
    root["success"] = false;
    root["error"] = message;
  });
  const char *status = status_line(code);
  if (status == nullptr) {
    request->send(code, "application/json", body.c_str());
    return;
  }
  this->send_status_(request, status, nullptr, body.c_str());
}

ArduinoJson::Allocator *WebDeviceDashboard::json_allocator_() const {
#ifdef USE_PSRAM
  static json::SpiRamAllocator allocator;
  return &allocator;
#else
  return ArduinoJson::detail::DefaultAllocator::instance();
#endif
}

// How much of such an answer goes out at a time.
static const size_t CHUNK_BYTES = 512;

// A chunk at a time: such an answer needs no block of its own size, and is never cut where
// build_json cuts one, at 5 119 bytes. A failed allocation leaves members out and the rest would
// still serialize: that answer is a 503, and the call can be made again, sent from a literal as
// the heap just ran out. The chunk's buffer comes from the document's allocator for as long as the
// answer takes, so no RAM is held between answers.
void WebDeviceDashboard::send_doc_(AsyncWebServerRequest *request, const JsonDocument &doc) {
  ArduinoJson::Allocator *allocator = this->json_allocator_();
  char *buffer = doc.overflowed() ? nullptr : static_cast<char *>(allocator->allocate(CHUNK_BYTES));
  if (buffer == nullptr) {
    ESP_LOGW(TAG, "An answer did not fit the heap");
    this->send_status_(request, "503 Service Unavailable", nullptr,
                       R"({"success":false,"error":"Device is low on memory; try again"})");
    return;
  }
  chunk_writer::ChunkWriter writer(request, buffer, CHUNK_BYTES);
  serializeJson(doc, writer);
  writer.finish();
  allocator->deallocate(buffer);
}

void WebDeviceDashboard::send_success_(AsyncWebServerRequest *request, const char *message) {
  auto body = json::build_json([message](JsonObject root) {
    root["success"] = true;
    root["message"] = message;
  });
  request->send(200, "application/json", body.c_str());
}

void WebDeviceDashboard::send_status_(AsyncWebServerRequest *request, const char *status, const char *allow,
                                      const char *body) {
#ifdef USE_ESP32
  // By hand because AsyncWebServerRequest::send() turns every status it does not
  // know into a 500, and because httpd_resp_set_hdr() keeps the pointer it is
  // given rather than a copy: every argument here is a literal.
  httpd_req_t *req = *request;
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  if (allow != nullptr)
    httpd_resp_set_hdr(req, "Allow", allow);
  httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
#else
  request->send(atoi(status), "application/json", body);
#endif
}

void WebDeviceDashboard::handle_page_(AsyncWebServerRequest *request) {
  auto *response = request->beginResponse(200, "text/html", INDEX_GZ, sizeof(INDEX_GZ));
  response->addHeader("Content-Encoding", "gzip");
  response->addHeader("Cache-Control", "public, max-age=3600");
  request->send(response);
}

void WebDeviceDashboard::handle_info_(AsyncWebServerRequest *request) {
  auto body = json::build_json([this](JsonObject root) {
    // std::string values are copied into the document; a const char* into a local buffer is not.
    root["name"] = (App.get_friendly_name().empty() ? App.get_name() : App.get_friendly_name()).str();
    char mac[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
    std::string base_mac = get_mac_address_pretty_into_buffer(mac);
    root["base_mac_address"] = base_mac;
    std::string active_mac = base_mac;
#ifdef USE_ETHERNET
    if (ethernet::global_eth_component != nullptr)
      active_mac = ethernet::global_eth_component->get_eth_mac_address_pretty_into_buffer(mac);
#endif
    root["mac_address"] = active_mac;
    root["version"] = ESPHOME_VERSION;
#ifdef USE_WEB_DEVICE_DASHBOARD_BOARD_INFO
    this->write_board_(root);
#endif
  });
  request->send(200, "application/json", body.c_str());
}

#ifdef USE_WEB_DEVICE_DASHBOARD_BOARD_INFO
// The identity jethome_board_info read from the CPU board's EEPROM, verbatim, plus the
// chip's own eFuse MACs in the header's two formats.
void WebDeviceDashboard::write_board_(JsonObject root) {
  using namespace jethome_board_info;
  auto *board = this->board_;
  JsonObject out = root["board"].to<JsonObject>();
  out["valid"] = board->is_valid();
  if (!board->is_valid())
    return;
  out["header_version"] = board->get_header_version();
  out["boardname"] = board->get_boardname();
  out["boardversion"] = board->get_boardversion();
  out["board_serial"] = board->get_board_serial();
  out["usid"] = board->get_usid();
  out["cpuid"] = board->get_cpuid();
  out["mac"] = format_mac_plain(board->get_mac());
  out["timestamp"] = board->get_timestamp();
  out["signature_version"] = board->get_signature_version();
  if (board->get_signature_version() != SIG_NONE)
    out["signature"] = format_hex(board->get_signature(), SIGNATURE_SIZE);
  if (board->has_device_identity()) {
    JsonObject identity = out["identity"].to<JsonObject>();
    identity["model"] = board->get_device_model();
    identity["serial"] = board->get_device_serial();
    identity["hw_revision"] = board->get_hw_revision();
  } else {
    out["identity"] = nullptr;
  }
#ifdef USE_ESP32
  JsonObject efuse = out["efuse"].to<JsonObject>();
  uint8_t mac[6];
  efuse["factory_mac"] = nullptr;
  if (esp_efuse_read_field_blob(ESP_EFUSE_MAC_FACTORY, mac, 48) == ESP_OK)
    efuse["factory_mac"] = format_mac(mac);
  efuse["custom_mac"] = nullptr;
#ifdef USE_ESP32_VARIANT_ESP32
  const esp_efuse_desc_t **custom = ESP_EFUSE_MAC_CUSTOM;
#else
  const esp_efuse_desc_t **custom = ESP_EFUSE_USER_DATA_MAC_CUSTOM;
#endif
  if (esp_efuse_read_field_blob(custom, mac, 48) == ESP_OK)
    efuse["custom_mac"] = format_mac_plain(mac);
#endif
  // What the identity card shows: the record's fields, or the serial a v3 header carries.
  if (!board->get_device_serial().empty())
    root["serial_number"] = board->get_device_serial();
  if (!board->get_device_model().empty())
    root["device_model"] = board->get_device_model();
  if (!board->get_hw_revision().empty())
    root["hw_revision"] = board->get_hw_revision();
}
#endif  // USE_WEB_DEVICE_DASHBOARD_BOARD_INFO

#ifdef USE_ESP32
static const char *reset_reason_name() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
      return "power-on";
    case ESP_RST_EXT:
      return "external";
    case ESP_RST_SW:
      return "software";
    case ESP_RST_PANIC:
      return "panic";
    case ESP_RST_INT_WDT:
      return "interrupt watchdog";
    case ESP_RST_TASK_WDT:
      return "task watchdog";
    case ESP_RST_WDT:
      return "watchdog";
    case ESP_RST_DEEPSLEEP:
      return "deep sleep";
    case ESP_RST_BROWNOUT:
      return "brownout";
    case ESP_RST_SDIO:
      return "sdio";
    default:
      return "unknown";
  }
}
#endif

// Interface + address of the active link, shared by /status and /network.
struct LinkInfo {
  const char *connection{"none"};
  const char *netif_key{nullptr};
  bool rssi_valid{false};
  int8_t rssi{0};
};

static LinkInfo link_info() {
  LinkInfo info;
#ifdef USE_WIFI
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    info.connection = "wifi";
    info.netif_key = "WIFI_STA_DEF";
    info.rssi_valid = true;
    info.rssi = wifi::global_wifi_component->wifi_rssi();
  }
#endif
#ifdef USE_ETHERNET
  if (ethernet::global_eth_component != nullptr && ethernet::global_eth_component->is_connected()) {
    info.connection = "ethernet";
    info.netif_key = "ETH_DEF";
  }
#endif
  return info;
}

static void write_ip_address(JsonObject root) {
  root["ip_address"] = nullptr;
#ifdef USE_NETWORK
  for (const auto &ip : network::get_ip_addresses()) {
    if (ip.is_set()) {
      char buf[network::IP_ADDRESS_BUFFER_SIZE];
      root["ip_address"] = std::string(ip.str_to(buf));
      break;
    }
  }
#endif
}

void WebDeviceDashboard::handle_status_(AsyncWebServerRequest *request) {
  auto body = json::build_json([this](JsonObject root) {
#ifdef USE_API
    root["ha_connected"] = api::global_api_server != nullptr && api::global_api_server->is_connected();
#endif
    // 64-bit: a 32-bit millis() would send the uptime back to zero every 49.7 days.
    root["uptime_s"] = millis_64() / 1000;
#ifdef USE_ESP32
    root["reset_reason"] = reset_reason_name();
#else
    root["reset_reason"] = "unknown";
#endif
    const LinkInfo link = link_info();
    root["connection_type"] = link.connection;
    root["rssi"] = nullptr;
    if (link.rssi_valid)
      root["rssi"] = link.rssi;
    write_ip_address(root);
    // A saved change that applies on a restart, named by what saved it. Atomics only: this runs
    // on the server's task.
    JsonArray reasons = root["reboot_reasons"].to<JsonArray>();
#ifdef USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS
    if (this->temperature_slots_ != nullptr && this->temperature_slots_->reboot_required())
      reasons.add("temperature_slots");
#endif
    bool mqtt_waits = false;
#ifdef USE_MQTT_CONFIG
    // One snapshot, so the state, the error and the reboot flag never disagree.
    if (auto *mqtt = mqtt_config::global_mqtt_config; mqtt != nullptr) {
      const mqtt_config::MqttConfig::LiveStatus live = mqtt->live_status();
      JsonObject out = root["mqtt"].to<JsonObject>();
      out["available"] = true;
      out["enabled"] = live.running;
      out["connected"] = live.connected;
      out["state"] = mqtt_config::MqttConfig::state_key(live.state);
      if (const char *error = mqtt_config::MqttConfig::error_key(live.last_error); error != nullptr) {
        out["last_error"] = error;
      } else {
        out["last_error"] = nullptr;
      }
      mqtt_waits = live.reboot_required;
    }
#endif
#ifdef USE_MQTT_SUBSCRIPTIONS
    // Saved slots that differ from what runs, under the same reason: one notice covers both.
    if (auto *subs = mqtt_subscriptions::global_mqtt_subscriptions; subs != nullptr)
      mqtt_waits = mqtt_waits || subs->reboot_required();
#endif
    if (mqtt_waits)
      reasons.add("mqtt");
    root["reboot_required"] = reasons.size() != 0;
    if (reasons.size() == 0)
      root.remove("reboot_reasons");
  });
  request->send(200, "application/json", body.c_str());
}

#ifdef USE_ESP32
static void write_ip4(JsonObject root, const char *key, const esp_ip4_addr_t &addr) {
  char buf[16];
  if (addr.addr == 0) {
    root[key] = nullptr;
  } else {
    root[key] = std::string(esp_ip4addr_ntoa(&addr, buf, sizeof(buf)));
  }
}
#endif

// GET /api/device/network: the live link with gateway, subnet and DNS.
void WebDeviceDashboard::handle_network_(AsyncWebServerRequest *request) {
  auto body = json::build_json([](JsonObject root) {
    const LinkInfo link = link_info();
    root["hostname"] = App.get_name().str();
    root["connection_type"] = link.connection;
    write_ip_address(root);
    root["gateway"] = nullptr;
    root["subnet"] = nullptr;
    root["dns1"] = nullptr;
    root["dns2"] = nullptr;
#ifdef USE_ESP32
    esp_netif_t *netif = link.netif_key != nullptr ? esp_netif_get_handle_from_ifkey(link.netif_key) : nullptr;
    esp_netif_ip_info_t ip_info;
    if (netif != nullptr && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK) {
      write_ip4(root, "gateway", ip_info.gw);
      write_ip4(root, "subnet", ip_info.netmask);
    }
    esp_netif_dns_info_t dns;
    if (netif != nullptr && esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK)
      write_ip4(root, "dns1", dns.ip.u_addr.ip4);
    if (netif != nullptr && esp_netif_get_dns_info(netif, ESP_NETIF_DNS_BACKUP, &dns) == ESP_OK)
      write_ip4(root, "dns2", dns.ip.u_addr.ip4);
#endif
    root["ssid"] = nullptr;
    root["rssi"] = nullptr;
    if (link.rssi_valid) {
      root["rssi"] = link.rssi;
#ifdef USE_WIFI
      char ssid[wifi::SSID_BUFFER_SIZE];
      root["ssid"] = std::string(wifi::global_wifi_component->wifi_ssid_to(ssid));
#endif
    }
    bool eth_connected = false;
#ifdef USE_ETHERNET
    eth_connected = ethernet::global_eth_component != nullptr && ethernet::global_eth_component->is_connected();
#endif
    root["ethernet_connected"] = eth_connected;
  });
  request->send(200, "application/json", body.c_str());
}

// The media type on its own: parameters dropped, surrounding space gone, case ignored. The
// one type, not anything that merely contains it.
static bool says_json(const optional<std::string> &content_type) {
  if (!content_type.has_value())
    return false;
  const std::string type = str_lower_case(str_until(content_type.value(), ';'));
  const size_t first = type.find_first_not_of(" \t");
  if (first == std::string::npos)
    return false;
  return type.compare(first, type.find_last_not_of(" \t") - first + 1, "application/json") == 0;
}

// Every route that reads a JSON body demands the type that names one. No HTML form can send it,
// so a page on another site cannot steer a browser's cached credentials at these routes even
// where the request carries no Origin for web_origin_guard to judge.
bool WebDeviceDashboard::require_json_(AsyncWebServerRequest *request) {
  if (says_json(request->get_header("Content-Type")))
    return true;
  this->send_error_(request, 415, "Expected Content-Type: application/json");
  return false;
}

#ifdef USE_WEB_AUTH
// GET /api/device/auth: who the server lets in, and whether that is still the factory pair.
void WebDeviceDashboard::handle_auth_get_(AsyncWebServerRequest *request) {
  auto *auth = web_auth::global_web_auth;
  if (auth == nullptr) {
    this->send_error_(request, 503, "Web auth not available");
    return;
  }
  const web_auth::WebAuth::Status status = auth->status();
  auto body = json::build_json([&status](JsonObject root) {
    root["username"] = status.username;
    root["password_length"] = status.password_length;
    root["is_default"] = status.is_default;
  });
  request->send(200, "application/json", body.c_str());
}

// POST {"username", "password"}. The new pair is checked here and applied from the loop task,
// so this request still answers under the old one and the browser is asked for the new one on
// the page's next call.
void WebDeviceDashboard::handle_auth_set_(AsyncWebServerRequest *request) {
  if (!this->require_json_(request))
    return;
  if (this->body_too_large_) {
    this->send_error_(request, 413, "Request body over 4 KiB");
    return;
  }
  auto *auth = web_auth::global_web_auth;
  if (auth == nullptr) {
    this->send_error_(request, 503, "Web auth not available");
    return;
  }
  JsonDocument doc = json::parse_json(this->body_);
  if (doc.isNull() || !doc.is<JsonObject>()) {
    this->send_error_(request, 400, "Invalid JSON");
    return;
  }
  // A number or a null here would read as an empty string further down and shut the device
  // behind credentials nobody typed.
  if (!doc["username"].is<const char *>() || !doc["password"].is<const char *>()) {
    this->send_error_(request, 400, "'username' and 'password' must be strings");
    return;
  }
  // Straight to std::string: a JSON string may carry a NUL, and through a C string the field
  // would end there — a password stored shorter than the one that was sent, reported as saved.
  const std::string username = doc["username"].as<std::string>();
  const std::string password = doc["password"].as<std::string>();
  if (const char *error = web_auth::WebAuth::validate(username, password); error != nullptr) {
    this->send_error_(request, 400, error);
    return;
  }
  // Preferences are written from the loop task; storing them on the server's task would race
  // the pending-write list it flushes. Named, so a second POST arriving before the loop runs
  // replaces the first instead of queueing a second write of the pair the server is reading.
  this->defer("web-auth", [auth, username, password]() { auth->set_credentials(username, password); });
  this->send_success_(request, "Credentials updated");
}
#endif  // USE_WEB_AUTH

#ifdef USE_MQTT_CONFIG
// GET /api/device/mqtt: the stored settings, never the password, and what runs this boot.
// Built on the loop task, which owns the record and the strings.
void WebDeviceDashboard::handle_mqtt_get_(AsyncWebServerRequest *request) {
  auto *mqtt = mqtt_config::global_mqtt_config;
  if (mqtt == nullptr) {
    this->send_error_(request, 503, "MQTT not available");
    return;
  }
  std::string json;
  const bool read = this->run_on_loop_([&]() {
    JsonDocument doc;
    mqtt->write_settings_json(doc.to<JsonObject>());
    serializeJson(doc, json);
    return true;
  });
  if (!read) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  request->send(200, "application/json", json.c_str());
}

// POST /api/device/mqtt: a partial update. The types are read here; the values are judged,
// stored and applied on the loop task, in one job, so the answer describes what was done.
void WebDeviceDashboard::handle_mqtt_set_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  auto *mqtt = mqtt_config::global_mqtt_config;
  if (mqtt == nullptr) {
    this->send_error_(request, 503, "MQTT not available");
    return;
  }
  mqtt_config::MqttPatch patch;
  if (const std::string error = mqtt_config::parse_patch(doc.as<JsonObjectConst>(), patch); !error.empty()) {
    this->send_error_(request, 400, error.c_str());
    return;
  }
  mqtt_config::MqttConfig::UpdateResult result{};
  const bool ran = this->run_on_loop_([&]() {
    result = mqtt->update(patch);
    return true;
  });
  if (!ran) {
    // The loop task never took the job: nothing was stored and nothing will be.
    this->send_error_(request, 503, "Device busy");
    return;
  }
  if (result.code != 200) {
    this->send_error_(request, result.code, result.message);
    return;
  }
  auto body = json::build_json([&result](JsonObject root) {
    root["success"] = true;
    root["message"] = result.message;
    root["reboot_required"] = result.reboot_required;
    root["started"] = result.started;
    root["discovery_cleanup"] = mqtt_config::MqttConfig::cleanup_key(result.cleanup);
  });
  request->send(200, "application/json", body.c_str());
}
#endif  // USE_MQTT_CONFIG

#ifdef USE_MQTT_SUBSCRIPTIONS
// GET /api/device/mqtt/subscriptions: every slot as saved, with what runs. Built on the loop
// task, which reads the file and owns the slots.
namespace {

// ArduinoJson's writer that sends a buffer at a time, as web_schedule_editor's: the answer is
// never a block of its own size. On the host the stand-in's stream takes the chunks.
class ChunkWriter {
 public:
  ChunkWriter(AsyncWebServerRequest *request, char *buffer, size_t size)
      : request_(request), buffer_(buffer), size_(size) {
#ifdef USE_ESP32
    httpd_resp_set_type(*request, "application/json");
#else
    this->stream_ = request->beginResponseStream("application/json");
#endif
  }
  size_t write(uint8_t c) { return this->write(&c, 1); }
  size_t write(const uint8_t *data, size_t length) {
    for (size_t done = 0; done < length;) {
      const size_t n = std::min(length - done, this->size_ - this->used_);
      memcpy(this->buffer_ + this->used_, data + done, n);
      this->used_ += n;
      done += n;
      if (this->used_ == this->size_)
        this->flush_();
    }
    return length;
  }
  void finish() {
    this->flush_();
#ifdef USE_ESP32
    // Ends the body even after a chunk failed: the client sees it cut short, not hanging.
    httpd_resp_send_chunk(*this->request_, nullptr, 0);
#else
    this->request_->send(this->stream_);
#endif
  }

 protected:
  void flush_() {
#ifdef USE_ESP32
    if (this->used_ > 0 && !this->failed_)
      this->failed_ = httpd_resp_send_chunk(*this->request_, this->buffer_, this->used_) != ESP_OK;
#else
    this->stream_->print(std::string(this->buffer_, this->used_));
#endif
    this->used_ = 0;
  }
  AsyncWebServerRequest *request_;
  char *buffer_;
  size_t size_;
  size_t used_{0};
#ifdef USE_ESP32
  bool failed_{false};
#else
  AsyncResponseStream *stream_;
#endif
};

}  // namespace

void WebDeviceDashboard::handle_mqtt_subscriptions_get_(AsyncWebServerRequest *request) {
  auto *subs = mqtt_subscriptions::global_mqtt_subscriptions;
  if (subs == nullptr) {
    this->send_error_(request, 503, "MQTT subscriptions not available");
    return;
  }
  // Refused, not started, when it would leave the rest of the device too little internal RAM.
  if (!subs->room_to_answer()) {
    this->send_error_(request, 503, "Device is low on memory; try again");
    return;
  }
  // Built on the loop task, which owns the slots, and sent from here a chunk at a time: with 16
  // slots the answer reaches some 41 KB, and as one string it would need one block of twice that.
  mqtt_subscriptions::Document document;
  const bool read = this->run_on_loop_([&]() {
    subs->write_api_json(document.doc.to<JsonObject>());
    return true;
  });
  if (!read) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  // A failed allocation drops members silently; what is left would still serialize.
  if (document.doc.overflowed()) {
    ESP_LOGW(TAG, "The subscriptions answer did not fit the heap");
    this->send_error_(request, 503, "Device is low on memory; try again");
    return;
  }
  ChunkWriter writer(request, this->chunk_, sizeof(this->chunk_));
  serializeJson(document.doc, writer);
  writer.finish();
}

// POST /api/device/mqtt/subscriptions: saves or clears one slot. Read, judge and write are one
// job on the loop task, so a file restored meanwhile is what the change applies to.
void WebDeviceDashboard::handle_mqtt_subscriptions_set_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  auto *subs = mqtt_subscriptions::global_mqtt_subscriptions;
  if (subs == nullptr) {
    this->send_error_(request, 503, "MQTT subscriptions not available");
    return;
  }
  using Result = mqtt_subscriptions::MqttSubscriptions::Result;
  Result result = Result::OK;
  std::string message;
  bool reboot_required = false;
  const bool ran = this->run_on_loop_([&]() {
    result = subs->post(doc.as<JsonObjectConst>(), &message, &reboot_required);
    return true;
  });
  if (!ran) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  if (const int code = mqtt_subscriptions::MqttSubscriptions::http_status(result); code != 200) {
    this->send_error_(request, code, message.c_str());
    return;
  }
  auto body = json::build_json([&](JsonObject root) {
    root["success"] = true;
    root["message"] = message;
    root["reboot_required"] = reboot_required;
  });
  request->send(200, "application/json", body.c_str());
}
#endif  // USE_MQTT_SUBSCRIPTIONS

// GET /api/device/capabilities: what this firmware has, so the page knows which screens to
// draw and which routes exist. A key is present only when the capability is; one that has no
// detail to carry is `true`.
void WebDeviceDashboard::handle_capabilities_(AsyncWebServerRequest *request) {
  auto body = json::build_json([this](JsonObject root) {
    root["reboot"] = true;
    JsonObject factory_reset = root["factory_reset"].to<JsonObject>();
    factory_reset["clears_storage"] = false;
#ifdef USE_WEB_DEVICE_DASHBOARD_STORAGE
    if (this->storage_ != nullptr) {
      factory_reset["clears_storage"] = true;
      // What the mount is, not how full it is: usage is live, this route is not polled, and
      // web_file_browser's own `info` already answers it from the same getter.
      JsonObject storage = root["storage"].to<JsonObject>();
      storage["type"] = this->storage_->get_filesystem_type();
      storage["base_path"] = this->storage_->get_base_path();
      storage["mounted"] = this->storage_->is_mounted();
    }
#endif
    const RollbackTarget target = this->rollback_target_();
    if (target.available()) {
      JsonObject rollback = root["rollback"].to<JsonObject>();
      rollback["partition"] = target.partition;
      if (!target.version.empty())
        rollback["version"] = target.version;
      if (!target.project_name.empty())
        rollback["project_name"] = target.project_name;
    }
#ifdef USE_WEB_DEVICE_DASHBOARD_FORGET_API_KEY
    root["forget_api_key"] = true;
#endif
    if (this->files_url_prefix_ != nullptr) {
      JsonObject files = root["files"].to<JsonObject>();
      files["url_prefix"] = this->files_url_prefix_;
    }
    if (this->automations_url_prefix_ != nullptr) {
      JsonObject automations = root["automations"].to<JsonObject>();
      automations["url_prefix"] = this->automations_url_prefix_;
    }
    if (this->climates_url_prefix_ != nullptr) {
      JsonObject climates = root["climates"].to<JsonObject>();
      climates["url_prefix"] = this->climates_url_prefix_;
    }
    if (this->schedules_url_prefix_ != nullptr) {
      JsonObject schedules = root["schedules"].to<JsonObject>();
      schedules["url_prefix"] = this->schedules_url_prefix_;
    }
#ifdef USE_CONFIG_JSON
    auto *keeper = config_json::global_config_json_keeper;
    if (keeper != nullptr) {
      JsonObject entity_settings = root["entity_settings"].to<JsonObject>();
      JsonArray types = entity_settings["types"].to<JsonArray>();
      for (auto *settings : keeper->settings())
        types.add(settings->get_key());
    }
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_BOARD_INFO
    root["board_info"] = true;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS
    if (this->temperature_slots_ != nullptr)
      root["temperature_slots"] = true;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_MODBUS_MAP
    if (this->modbus_map_ != nullptr)
      write_modbus_map_(root["modbus"].to<JsonObject>(), *this->modbus_map_);
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_TIMEZONE
    if (this->timezone_settings_ != nullptr)
      root["time"] = true;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS
    if (this->virtual_inputs_ != nullptr)
      root["virtual_inputs"] = true;
#endif
#ifdef USE_WEB_DEVICE_DASHBOARD_METER
    if (this->meter_settings_ != nullptr)
      root["meter"] = true;
#endif
#ifdef USE_MQTT_CONFIG
    if (mqtt_config::global_mqtt_config != nullptr)
      root["mqtt"] = true;
#endif
#ifdef USE_MQTT_SUBSCRIPTIONS
    if (auto *subs = mqtt_subscriptions::global_mqtt_subscriptions; subs != nullptr)
      root["mqtt_subscriptions"]["max_slots"] = subs->max_slots();
#endif
  });
  request->send(200, "application/json", body.c_str());
}

#ifdef USE_WEB_DEVICE_DASHBOARD_MODBUS_MAP
// The shape client/device/types.ts reads: both tables even when empty, the optional fields only
// when the map gives them.
void WebDeviceDashboard::write_modbus_map_(JsonObject modbus, const modbus_map::ModbusMap &map) {
  JsonArray bits = modbus["bits"].to<JsonArray>();
  for (const auto &range : map.bits()) {
    JsonObject entry = bits.add<JsonObject>();
    entry["address"] = range.address;
    entry["last_address"] = range.last_address;
    entry["count"] = range.count;
    entry["writable"] = range.writable;
    entry["name"] = range.name;
  }
  JsonArray registers = modbus["registers"].to<JsonArray>();
  for (const auto &range : map.registers()) {
    JsonObject entry = registers.add<JsonObject>();
    entry["address"] = range.address;
    entry["last_address"] = range.last_address;
    entry["count"] = range.count;
    entry["writable"] = range.writable;
    entry["name"] = range.name;
    entry["value_type"] = range.value_type;
    if (range.scale > 0.0f)
      entry["scale"] = range.scale;
    if (range.unit != nullptr)
      entry["unit"] = range.unit;
    if (range.no_value >= 0)
      entry["no_value"] = range.no_value;
  }
  if (map.has_courtesy_response()) {
    JsonObject courtesy = modbus["courtesy_response"].to<JsonObject>();
    courtesy["last_address"] = map.courtesy_last_address();
    courtesy["value"] = map.courtesy_value();
  }
}
#endif

bool WebDeviceDashboard::read_json_body_(AsyncWebServerRequest *request, JsonDocument &doc) {
  if (!this->require_json_(request))
    return false;
  if (this->body_too_large_) {
    this->send_error_(request, 413, "Request body over 4 KiB");
    return false;
  }
  doc = json::parse_json(this->body_);
  if (doc.isNull() || !doc.is<JsonObject>()) {
    this->send_error_(request, 400, "Invalid JSON");
    return false;
  }
  return true;
}

// A stray POST is one page load away, and every route that takes this is one-way. The token is
// the tail of base_mac_address, so confirming means having read /api/device/info of this
// device rather than having followed a link. Not the active MAC: on a build with Ethernet
// that is a different one, and the answer names which is meant.
bool WebDeviceDashboard::check_confirm_(AsyncWebServerRequest *request, JsonDocument &doc) {
  if (!this->read_json_body_(request, doc))
    return false;
  if (!(doc["confirm"] | false)) {
    this->send_error_(request, 400, "'confirm' must be true");
    return false;
  }
  char buf[MAC_ADDRESS_PRETTY_BUFFER_SIZE];
  const std::string mac = get_mac_address_pretty_into_buffer(buf);
  const std::string expected = mac.substr(mac.size() - CONFIRM_TOKEN_LEN);
  const char *token = doc["confirm_token"];
  if (token == nullptr || !str_equals_case_insensitive(token, expected)) {
    ESP_LOGW(TAG, "Refusing a system action: wrong confirm_token");
    this->send_error_(request, 403, "'confirm_token' must be the last three octets of base_mac_address");
    return false;
  }
  return true;
}

// POST /api/device/system/reboot
void WebDeviceDashboard::handle_reboot_(AsyncWebServerRequest *request) {
  if (!this->check_confirm_(request))
    return;
  ESP_LOGI(TAG, "Reboot requested over the API");
  this->send_success_(request, "Rebooting");
  this->reboot_();
}

// POST /api/device/system/factory-reset
void WebDeviceDashboard::handle_factory_reset_(AsyncWebServerRequest *request) {
  if (!this->check_confirm_(request))
    return;
  ESP_LOGW(TAG, "Factory reset requested over the API");
  this->send_success_(request, "Factory reset, rebooting");
  this->factory_reset_();
}

// POST /api/device/system/rollback: the other app slot becomes the next boot, when
// firmware_rollback says it holds one the bootloader would boot. Availability is answered
// before the confirmation because it is about the firmware, not about the request. The select
// runs on the loop task: the display menu selects there too, and the check and the switch
// must not interleave with it; it also keeps the image hash off the server task's stack (#64).
void WebDeviceDashboard::handle_rollback_(AsyncWebServerRequest *request) {
  const RollbackTarget target = this->rollback_target_();
  if (!target.available()) {
    this->send_error_(request, 503, "No firmware to roll back to");
    return;
  }
  if (!this->check_confirm_(request))
    return;
  const char *error = nullptr;
  const bool selected = this->run_on_loop_([&]() {
    error = this->select_rollback_(target);
    return error == nullptr;
  });
  if (!selected) {
    // No error means the loop task never took the job: nothing was selected and nothing will be.
    this->send_error_(request, error == nullptr ? 503 : 500, error == nullptr ? "Device busy" : error);
    return;
  }
  this->send_success_(request, "Rolling back, rebooting");
  this->reboot_();
}

#ifdef USE_WEB_DEVICE_DASHBOARD_FORGET_API_KEY
// POST /api/device/system/forget-api-key: what the display menu's Forget HA does, the clear on
// the loop task as there, which owns the API server. The restart opens the window in which Home
// Assistant can add the device again; a clear that failed restarts nothing.
void WebDeviceDashboard::handle_forget_api_key_(AsyncWebServerRequest *request) {
  if (!this->check_confirm_(request))
    return;
  ESP_LOGW(TAG, "Forgetting the API key, requested over the API");
  bool ran = false;
  const bool cleared = this->run_on_loop_([&]() {
    ran = true;
    return this->clear_api_key_();
  });
  if (!cleared) {
    // Not run means the loop task never took the job: nothing was cleared and nothing will be.
    this->send_error_(request, ran ? 500 : 503, ran ? "The API key was not cleared" : "Device busy");
    return;
  }
  this->send_success_(request, "API key cleared, rebooting");
  this->reboot_();
}
#endif

RollbackTarget WebDeviceDashboard::rollback_target_() const { return firmware_rollback::rollback_target(); }

const char *WebDeviceDashboard::select_rollback_(const RollbackTarget &target) {
  return firmware_rollback::select_rollback(target);
}

void WebDeviceDashboard::restart_() { App.safe_reboot(); }

#ifdef USE_WEB_DEVICE_DASHBOARD_FORGET_API_KEY
// Made active, and every client dropped: a session left open until the restart could write a
// key of its own.
bool WebDeviceDashboard::clear_api_key_() {
  auto *api = api::global_api_server;
  if (api == nullptr || !api->clear_noise_psk(true))
    return false;
  for (auto &client : api->active_clients())
    client->on_fatal_error();
  return true;
}
#endif

bool WebDeviceDashboard::run_on_loop_(std::function<bool()> &&job) {
  return this->dispatcher_.run_on_loop(this, std::move(job));
}

// Both wait the answer out on the loop task: the server task is still holding the socket this
// was asked on. With mqtt_config they also wait for its Home Assistant cleanup: the client
// shuts down first in a reboot, so a removal still going out would be cut short.
void WebDeviceDashboard::reboot_() {
  this->set_timeout(this->action_delay_ms_, [this]() {
#ifdef USE_MQTT_CONFIG
    if (auto *mqtt = mqtt_config::global_mqtt_config; mqtt != nullptr) {
      mqtt->after_cleanup(mqtt_config::CLEANUP_WAIT_MS, [this]() { this->restart_(); });
      return;
    }
#endif
    this->restart_();
  });
}

// The steps the display menu's Factory reset takes, in that order: the entries leave the
// broker while the settings that name it still exist, and the preferences erase takes all of
// NVS with it, so the record asking for the wipe has to be written after it. The partition
// itself is wiped at the next boot, before anything mounts it.
void WebDeviceDashboard::factory_reset_() {
  this->set_timeout(this->action_delay_ms_, [this]() {
    auto wipe = [this]() {
      global_preferences->reset();
#ifdef USE_WEB_DEVICE_DASHBOARD_STORAGE
      if (this->storage_ != nullptr && !this->storage_->request_format())
        ESP_LOGE(TAG, "The user partition was not wiped and will not be");
#endif
      this->restart_();
    };
#ifdef USE_MQTT_CONFIG
    if (auto *mqtt = mqtt_config::global_mqtt_config; mqtt != nullptr) {
      mqtt->before_factory_reset(std::move(wipe));
      return;
    }
#endif
    wipe();
  });
}

#ifdef USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS
// A string: a 64-bit ROM does not survive a JavaScript number.
static std::string rom_text(uint64_t rom) { return str_sprintf("0x%016" PRIx64, rom); }

// "+0.3", "-0.3" or "0.0": the sign says which way a reading moves, and zero moves it nowhere.
static std::string offset_text(float celsius) {
  return celsius == 0.0f ? std::string("0.0") : str_sprintf("%+.1f", celsius);
}

// GET /api/device/temperature-slots: the dallas_scan slots up to the last one bound at boot, in
// the saved table or holding an offset or a label, numbered from 1 as the sensor names and the log
// number them. A freed slot between bound ones keeps its row, as it does in the panel's
// Temperatures menu. Read on the loop task, where a forget or an assign that cannot write the table
// puts it back, and which owns the labels.
void WebDeviceDashboard::handle_temperature_slots_(AsyncWebServerRequest *request) {
  auto *scan = this->temperature_slots_;
  if (scan == nullptr) {
    this->send_error_(request, 404, "No temperature slots");
    return;
  }
  // Up to 64 slots with their labels: past what build_json takes, so it goes out a chunk at a time.
  JsonDocument doc(this->json_allocator_());
  const bool read = this->run_on_loop_([&]() {
    write_temperature_slots_(doc.to<JsonObject>(), scan);
    return true;
  });
  if (!read) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  this->send_doc_(request, doc);
}

// What a forget or an assign edits is the saved table, so that is what a row describes; `name`
// and `running_address` are what this boot's sensor is until the reboot.
void WebDeviceDashboard::write_temperature_slots_(JsonObject root, dallas_scan::DallasScan *scan) {
  const bool writable = scan->can_save();
  root["max_slots"] = scan->max_sensors();
  root["reboot_required"] = scan->reboot_required();
  // Not the rows' can_forget: offsets and labels alone are something to forget for every slot.
  root["can_forget_all"] = writable && scan->can_forget(-1);
  // Floats, which print to their own precision: 0.1f as a double would print 0.100000001.
  root["max_offset"] = dallas_scan::DallasScan::MAX_OFFSET;
  root["offset_step"] = dallas_scan::DallasScan::OFFSET_STEP;
  // Its presence tells the page this firmware keeps labels.
  const bool labels = scan->labels_supported();
  if (labels)
    root["max_label_length"] = panel_text::LABEL_MAX_LENGTH;
  JsonArray slots = root["slots"].to<JsonArray>();
  size_t rows = std::max(scan->used_slots(), scan->saved_slots());
  // A free slot past them may hold an offset or a label for the sensor that takes it.
  for (size_t slot = rows; slot < scan->max_sensors(); slot++) {
    if (scan->offset(slot) != 0.0f || !scan->label(slot).empty())
      rows = slot + 1;
  }
  for (size_t slot = 0; slot < rows; slot++) {
    JsonObject entry = slots.add<JsonObject>();
    entry["slot"] = slot + 1;
    entry["name"] = scan->slot_name(slot);
    const uint64_t saved = scan->saved_address(slot);
    entry["free"] = saved == 0 && !scan->pinned(slot);
    entry["listed"] = scan->pinned(slot);
    if (saved != 0)
      entry["address"] = rom_text(saved);
    entry["can_forget"] = writable && scan->can_forget(slot);
    const bool pending = scan->slot_pending(slot);
    entry["pending"] = pending;
    if (const uint64_t running = scan->address(slot); pending && running != 0)
      entry["running_address"] = rom_text(running);
    if (!scan->pinned(slot)) {
      entry["offset"] = scan->offset(slot);
      if (labels)
        entry["label"] = scan->label(slot);
    }
  }
}

// What a forget or an assign answers once the saved table is written: whether it now waits for a
// reboot, read on the loop task right after the write, so a /status poll after it agrees. @p waits
// is what the message says then.
void WebDeviceDashboard::send_slot_change_(AsyncWebServerRequest *request, std::string message, bool reboot_required,
                                           const char *waits) {
  if (reboot_required)
    message += waits;
  auto body = json::build_json([&message, reboot_required](JsonObject root) {
    root["success"] = true;
    root["message"] = message;
    root["reboot_required"] = reboot_required;
  });
  request->send(200, "application/json", body.c_str());
}

// POST /api/device/temperature-slots/forget: {"slot": N} or {"all": true}, confirmed as the
// system actions are. What would change nothing is refused before anything happens. The check
// and the write go over to the loop task together, where the panel's Confirm runs too, and the
// answer says what they did.
void WebDeviceDashboard::handle_temperature_slots_forget_(AsyncWebServerRequest *request) {
  auto *scan = this->temperature_slots_;
  if (scan == nullptr) {
    this->send_error_(request, 404, "No temperature slots");
    return;
  }
  JsonDocument doc;
  if (!this->check_confirm_(request, doc))
    return;
  if (!this->check_slots_writable_(request, scan))
    return;
  // By presence, not value: {"slot": 1, "all": false} names both, and which one won would be a
  // guess. isUnbound(), not isNull(): an explicit null is a key the caller wrote.
  const bool has_slot = !doc["slot"].isUnbound();
  const bool all = !doc["all"].isUnbound();
  if (has_slot && all) {
    this->send_error_(request, 400, "'slot' and 'all' exclude each other");
    return;
  }
  if (!has_slot && !all) {
    this->send_error_(request, 400, "'slot' or 'all' is required");
    return;
  }
  JsonVariant number = doc["slot"];
  JsonVariant every = doc["all"];
  if (all && !(every.is<bool>() && every.as<bool>())) {
    this->send_error_(request, 400, "'all' must be true");
    return;
  }
  int slot = -1;
  if (!all) {
    size_t index;
    if (!this->read_slot_(request, number, index))
      return;
    slot = static_cast<int>(index);
  }
  int code = 0;
  std::string why;
  bool waits = false;
  // What goes with every slot.
  bool offsets = false;
  bool labels = false;
  const bool stored = this->run_on_loop_([&]() {
    if (!scan->can_forget(slot)) {
      code = 409;
      why = all                        ? std::string("Nothing to forget: every slot is free or listed in YAML")
            : scan->pinned(slot)       ? str_sprintf("Slot %d belongs to a sensor listed in YAML", slot + 1)
            : scan->slot_pending(slot) ? str_sprintf("Slot %d is free after a reboot", slot + 1)
                                       : str_sprintf("Slot %d is free", slot + 1);
      return false;
    }
    // Listed slots hold none, so every offset and label is one this clears.
    for (size_t i = 0; all && i < scan->max_sensors(); i++) {
      offsets |= scan->offset(i) != 0.0f;
      labels |= !scan->label(i).empty();
    }
    if (!scan->forget_and_save(slot)) {
      code = 500;
      why = "The slot table was not written";
      return false;
    }
    waits = scan->reboot_required();
    return true;
  });
  if (!stored) {
    // No code means the loop task never took the job: nothing was forgotten.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  if (all) {
    ESP_LOGW(TAG, "Forgot every temperature slot over the API");
    // The offsets and labels are gone already, so the reboot the answer may name is the slots' alone.
    const char *cleared = offsets && labels ? "Offsets and labels cleared"
                          : offsets         ? "Offsets cleared"
                          : labels          ? "Labels cleared"
                                            : nullptr;
    if (cleared != nullptr) {
      this->send_slot_change_(request, std::string(cleared) + "; every slot forgotten", waits,
                              ", applies after a reboot");
    } else {
      this->send_slot_change_(request, "Every slot forgotten", waits);
    }
  } else {
    ESP_LOGW(TAG, "Forgot temperature slot %d over the API", slot + 1);
    this->send_slot_change_(request, str_sprintf("Slot %d forgotten", slot + 1), waits);
  }
}

// "0x" (or nothing) and 16 hex digits, the way /temperature-slots and the panel print a ROM.
// A std::string, not a C string: a JSON string may carry a NUL, and the text would end there.
static bool parse_rom(const std::string &text, uint64_t &rom) {
  const size_t start = text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X') ? 2 : 0;
  if (text.size() - start != 16)
    return false;
  rom = 0;
  for (size_t i = start; i < text.size(); i++) {
    const uint8_t digit = parse_hex_char(text[i]);
    if (digit == INVALID_HEX_CHAR)
      return false;
    rom = (rom << 4) | static_cast<uint64_t>(digit);
  }
  return true;
}

// POST /api/device/temperature-slots/assign: {"slot": N, "address": "0x…"}, confirmed as the
// system actions are. The device goes into slot N: a device already in another slot swaps with
// what slot N held, a new one takes slot N from its device. What dallas_scan would refuse is
// refused with the reason; the check and the write go over to the loop task together, as for a
// forget.
void WebDeviceDashboard::handle_temperature_slots_assign_(AsyncWebServerRequest *request) {
  auto *scan = this->temperature_slots_;
  if (scan == nullptr) {
    this->send_error_(request, 404, "No temperature slots");
    return;
  }
  JsonDocument doc;
  if (!this->check_confirm_(request, doc))
    return;
  if (!this->check_slots_writable_(request, scan))
    return;
  size_t slot;
  if (!this->read_slot_(request, doc["slot"], slot))
    return;
  uint64_t rom;
  JsonVariant address = doc["address"];
  if (!address.is<const char *>() || !parse_rom(address.as<std::string>(), rom)) {
    this->send_error_(request, 400, "'address' must be 16 hex digits, after an optional 0x");
    return;
  }
  const std::string hex = rom_text(rom);
  // About the address alone, so it does not wait for the loop task.
  if (!dallas_scan::DallasScan::valid_address(rom)) {
    this->send_error_(request, 400, (hex + " is not a thermometer ROM: wrong family or CRC").c_str());
    return;
  }
  int code = 0;
  std::string why;
  bool waits = false;
  const bool stored = this->run_on_loop_([&]() {
    switch (scan->check_assign(slot, rom)) {
      case dallas_scan::AssignCheck::OK:
        break;
      case dallas_scan::AssignCheck::BAD_SLOT:  // read_slot_ checked the range already
      case dallas_scan::AssignCheck::BAD_ADDRESS:
        code = 400;
        why = hex + " is not a thermometer ROM: wrong family or CRC";
        return false;
      case dallas_scan::AssignCheck::LISTED_SLOT:
        code = 409;
        why = str_sprintf("Slot %u belongs to a sensor listed in YAML", (unsigned) slot + 1);
        return false;
      case dallas_scan::AssignCheck::LISTED_ADDRESS:
        code = 409;
        why = hex + " belongs to a sensor listed in YAML";
        return false;
      case dallas_scan::AssignCheck::UNCHANGED:
        code = 409;
        why = str_sprintf("%s is in slot %u already", hex.c_str(), (unsigned) slot + 1);
        return false;
    }
    if (!scan->assign_and_save(slot, rom)) {
      code = 500;
      why = "The slot table was not written";
      return false;
    }
    waits = scan->reboot_required();
    return true;
  });
  if (!stored) {
    // No code means the loop task never took the job: nothing was assigned.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  ESP_LOGW(TAG, "Assigned %s to temperature slot %u over the API", hex.c_str(), (unsigned) slot + 1);
  this->send_slot_change_(request, str_sprintf("Slot %u assigned", (unsigned) slot + 1), waits);
}

// POST /api/device/temperature-slots/offset: {"slot": N, "offset": x}, x in °C. No confirmation:
// it takes effect at once and is undone the same way. What dallas_scan would refuse is refused
// with the reason; the check and the write go over to the loop task together, as for a forget.
void WebDeviceDashboard::handle_temperature_slots_offset_(AsyncWebServerRequest *request) {
  auto *scan = this->temperature_slots_;
  if (scan == nullptr) {
    this->send_error_(request, 404, "No temperature slots");
    return;
  }
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  if (!this->check_slots_writable_(request, scan))
    return;
  // This boot's slots are not the table then, and the file waits for a person to fix it.
  if (!scan->can_set_offset()) {
    this->send_error_(request, 503, "The slot file did not load; fix it and reboot");
    return;
  }
  size_t slot;
  if (!this->read_slot_(request, doc["slot"], slot))
    return;
  const float max = dallas_scan::DallasScan::MAX_OFFSET;
  const std::string range = str_sprintf("'offset' must be a number from %.1f to %.1f", -max, max);
  JsonVariant number = doc["offset"];
  if (!number.is<double>()) {  // any JSON number, an integer too
    this->send_error_(request, 400, range.c_str());
    return;
  }
  // Past float's range a double has no float to become; dallas_scan refuses NaN all the same.
  const double requested = number.as<double>();
  const float value = std::fabs(requested) <= std::numeric_limits<float>::max() ? static_cast<float>(requested) : NAN;
  int code = 0;
  std::string why;
  float held = 0.0f;
  const bool stored = this->run_on_loop_([&]() {
    switch (scan->check_offset(slot, value)) {
      case dallas_scan::OffsetCheck::OK:
        break;
      case dallas_scan::OffsetCheck::BAD_SLOT:  // read_slot_ checked the range already
      case dallas_scan::OffsetCheck::BAD_VALUE:
        code = 400;
        why = range;
        return false;
      case dallas_scan::OffsetCheck::LISTED_SLOT:
        code = 409;
        why = str_sprintf("Slot %u belongs to a sensor listed in YAML", (unsigned) slot + 1);
        return false;
    }
    if (!scan->set_offset_and_save(slot, value)) {
      code = 500;
      why = "The offset was not written";
      return false;
    }
    held = scan->offset(slot);
    return true;
  });
  if (!stored) {
    // No code means the loop task never took the job: nothing was set.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  const std::string text = offset_text(held);
  ESP_LOGI(TAG, "Set the offset of temperature slot %u to %s °C over the API", (unsigned) slot + 1, text.c_str());
  const std::string message = str_sprintf("Slot %u offset %s °C; applies now", (unsigned) slot + 1, text.c_str());
  auto body = json::build_json([&message, held](JsonObject root) {
    root["success"] = true;
    root["message"] = message;
    // The float itself, as /temperature-slots prints it: -0.3, not -0.30000001.
    root["offset"] = held;
  });
  request->send(200, "application/json", body.c_str());
}

// POST /api/device/temperature-slots/label: {"slot": N, "label": "text"}, "" to clear it. No
// confirmation: it shows at once and is undone the same way, and nothing reads it but the panel and
// the page. What dallas_scan would refuse is refused with the reason; the check and the write go
// over to the loop task together, which owns the labels.
void WebDeviceDashboard::handle_temperature_slots_label_(AsyncWebServerRequest *request) {
  auto *scan = this->temperature_slots_;
  if (scan == nullptr) {
    this->send_error_(request, 404, "No temperature slots");
    return;
  }
  if (!scan->labels_supported()) {
    this->send_error_(request, 404, "Slot labels need storage: file");
    return;
  }
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  if (!this->check_slots_writable_(request, scan))
    return;
  // This boot's slots are not the table then, and the file waits for a person to fix it.
  if (!scan->can_set_label()) {
    this->send_error_(request, 503, "The slot file did not load; fix it and reboot");
    return;
  }
  size_t slot;
  if (!this->read_slot_(request, doc["slot"], slot))
    return;
  const std::string rules = str_sprintf("'label' must be text of at most %u characters, with no control characters",
                                        (unsigned) panel_text::LABEL_MAX_LENGTH);
  JsonVariant value = doc["label"];
  if (!value.is<const char *>()) {
    this->send_error_(request, 400, rules.c_str());
    return;
  }
  // Straight to std::string: a NUL decoded from "\u0000" is a character the rules refuse, not the end.
  const std::string text = value.as<std::string>();
  int code = 0;
  std::string why;
  std::string held;
  const bool stored = this->run_on_loop_([&]() {
    switch (scan->check_label(slot, text)) {
      case dallas_scan::LabelCheck::OK:
        break;
      case dallas_scan::LabelCheck::BAD_SLOT:  // read_slot_ checked the range already
      case dallas_scan::LabelCheck::BAD_TEXT:
        code = 400;
        why = rules;
        return false;
      case dallas_scan::LabelCheck::LISTED_SLOT:
        code = 409;
        why = str_sprintf("Slot %u belongs to a sensor listed in YAML", (unsigned) slot + 1);
        return false;
    }
    if (!scan->set_label_and_save(slot, text)) {
      code = 500;
      why = "The label was not written";
      return false;
    }
    held = scan->label(slot);
    return true;
  });
  if (!stored) {
    // No code means the loop task never took the job: nothing was set.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  ESP_LOGI(TAG, "Set the label of temperature slot %u over the API", (unsigned) slot + 1);
  const std::string message = str_sprintf("Slot %u label %s", (unsigned) slot + 1, held.empty() ? "cleared" : "set");
  auto body = json::build_json([&message, &held](JsonObject root) {
    root["success"] = true;
    root["message"] = message;
    root["label"] = held;
  });
  request->send(200, "application/json", body.c_str());
}

// A file table whose partition did not mount: a forget, an assign, an offset or a label would
// change nothing, so the request is refused up front.
bool WebDeviceDashboard::check_slots_writable_(AsyncWebServerRequest *request, dallas_scan::DallasScan *scan) {
  if (scan->can_save())
    return true;
  this->send_error_(request, 503, "Temperature slot storage unavailable");
  return false;
}

bool WebDeviceDashboard::read_slot_(AsyncWebServerRequest *request, JsonVariant value, size_t &slot) {
  const int max = static_cast<int>(this->temperature_slots_->max_sensors());
  if (!value.is<int>() || value.as<int>() < 1 || value.as<int>() > max) {
    this->send_error_(request, 400, str_sprintf("'slot' must be a number from 1 to %d", max).c_str());
    return false;
  }
  slot = static_cast<size_t>(value.as<int>() - 1);
  return true;
}
#endif  // USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS

#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
// The servers the device was given and its own, the one it asks, and the last answer.
static void write_ntp(JsonObject ntp, const ntp_servers::NTPServers &servers) {
  JsonArray set = ntp["servers"].to<JsonArray>();
  for (const auto &server : servers.servers())
    set.add(server);
  ntp["fallback"] = servers.fallback();
  JsonArray fallback = ntp["fallback_servers"].to<JsonArray>();
  for (const char *server : servers.fallback_servers())
    fallback.add(server);
  ntp["current"] = nullptr;
  if (const char *current = servers.current(); current != nullptr)
    ntp["current"] = current;
  ntp["last_sync"] = nullptr;
  if (const auto &sync = servers.last_sync(); sync.has_value()) {
    JsonObject last = ntp["last_sync"].to<JsonObject>();
    last["time"] = static_cast<int64_t>(sync->time);
    last["server"] = sync->server;
  }
}
#endif

#ifdef USE_WEB_DEVICE_DASHBOARD_TIMEZONE
// What GET answers, and POST once it has changed something: the clock, the zone in effect and
// where it comes from, the zone chosen by hand and the compiled one, and the NTP servers.
std::string WebDeviceDashboard::time_json_(const timezone_settings::TimezoneSettings &settings) const {
  using namespace timezone_settings;
  const TimezoneSettings::Status status = settings.status();
  return json::build_json([this, &settings, &status](JsonObject root) {
    root["time"] = nullptr;
    if (status.time.has_value())
      root["time"] = static_cast<int64_t>(status.time.value());
    root["utc_offset"] = status.utc_offset;
    root["dst"] = status.dst;
    root["clock_source"] = nullptr;
    if (const char *clock = clock_source_name(settings.clock_source()); clock != nullptr)
      root["clock_source"] = clock;
    root["follow_homeassistant"] = settings.follow_homeassistant();
    root["zone_source"] = zone_source_name(settings.zone_source());
    root["zone"] = nullptr;
    root["posix"] = nullptr;
    if (settings.has_chosen_zone()) {
      const Zone &zone = settings.chosen_zone();
      if (!zone.name.empty())
        root["zone"] = zone.name;
      root["posix"] = zone.posix;
    }
    root["default_zone"] = settings.default_zone();
#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
    if (this->ntp_servers_ != nullptr)
      write_ntp(root["ntp"].to<JsonObject>(), *this->ntp_servers_);
#endif
  });
}

// GET /api/device/time. Read on the loop task, which owns the zone: Home Assistant's arrives
// there.
void WebDeviceDashboard::handle_time_get_(AsyncWebServerRequest *request) {
  auto *settings = this->timezone_settings_;
  if (settings == nullptr) {
    this->send_error_(request, 404, "No time settings");
    return;
  }
  std::string body;
  const bool read = this->run_on_loop_([&]() {
    body = time_json_(*settings);
    return true;
  });
  if (!read) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  request->send(200, "application/json", body.c_str());
}

// POST /api/device/time: {"follow_homeassistant"}, {"posix", "zone"}, {"time"}, {"ntp"}, or any
// of them together. A zone sent while the device follows Home Assistant is kept for later, not
// applied. No confirmation: it is undone the same way. Everything is checked before anything
// changes; the change and the answer go over to the loop task together.
void WebDeviceDashboard::handle_time_set_(AsyncWebServerRequest *request) {
  using timezone_settings::SetError;
  using timezone_settings::TimezoneSettings;
  auto *settings = this->timezone_settings_;
  if (settings == nullptr) {
    this->send_error_(request, 404, "No time settings");
    return;
  }
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  // isUnbound(), not isNull(): an explicit null is a key the caller wrote.
  JsonVariant follow = doc["follow_homeassistant"];
  JsonVariant zone = doc["zone"];
  JsonVariant posix = doc["posix"];
  JsonVariant epoch = doc["time"];
  const char *expected = "Expected 'follow_homeassistant', 'posix', 'zone' or 'time'";
  JsonVariant ntp;
#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
  // Without the servers it is a key like any other this route does not know.
  if (this->ntp_servers_ != nullptr) {
    ntp = doc["ntp"];
    expected = "Expected 'follow_homeassistant', 'posix', 'zone', 'time' or 'ntp'";
  }
#endif
  if (follow.isUnbound() && zone.isUnbound() && posix.isUnbound() && epoch.isUnbound() && ntp.isUnbound()) {
    this->send_error_(request, 400, expected);
    return;
  }
  if (!follow.isUnbound() && !follow.is<bool>()) {
    this->send_error_(request, 400, "'follow_homeassistant' must be true or false");
    return;
  }
  if (!zone.isUnbound() && !zone.isNull() && !zone.is<const char *>()) {
    this->send_error_(request, 400, "'zone' must be a string or null");
    return;
  }
  if (!posix.isUnbound() && !posix.is<const char *>()) {
    this->send_error_(request, 400, "'posix' must be a string");
    return;
  }
  // ArduinoJson keeps 1.5 and 1e9 as floats; an integer past int64 is one past the range too.
  if (!epoch.isUnbound() && !epoch.is<int64_t>() && !epoch.is<uint64_t>()) {
    this->send_error_(request, 400, "'time' must be an integer");
    return;
  }
  // The name alone says nothing the device can run on.
  if (posix.isUnbound() && !zone.isUnbound()) {
    this->send_error_(request, 422, "'zone' needs 'posix'");
    return;
  }
  const bool has_time = !epoch.isUnbound();
  const int64_t seconds = epoch.is<int64_t>() ? epoch.as<int64_t>() : INT64_MAX;
  if (has_time && TimezoneSettings::check_clock(seconds) != SetError::NONE) {
    this->send_error_(request, 422, timezone_settings::set_error_text(SetError::TIME_OUT_OF_RANGE));
    return;
  }
#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
  const bool has_ntp = !ntp.isUnbound();
  std::vector<std::string> ntp_list;
  bool ntp_list_given = false;
  bool ntp_fallback = false;
  bool ntp_fallback_given = false;
  if (has_ntp && !this->read_ntp_(request, ntp, ntp_list, ntp_list_given, ntp_fallback, ntp_fallback_given))
    return;
  ntp_servers::SetError ntp_error = ntp_servers::SetError::NONE;
#endif
  const bool has_zone = !posix.isUnbound();
  const bool configures = has_zone || !follow.isUnbound();
  timezone_settings::Zone chosen;
  if (has_zone) {
    // Straight to std::string: a NUL decoded from "\u0000" is a character, not the end.
    chosen.posix = posix.as<std::string>();
    if (zone.is<const char *>())
      chosen.name = zone.as<std::string>();
  }
  SetError error = SetError::NONE;
  std::string body;
  const bool changed = this->run_on_loop_([&]() {
    if (configures) {
      const bool following = follow.isUnbound() ? settings->follow_homeassistant() : follow.as<bool>();
      error = settings->configure(following, has_zone ? &chosen : nullptr);
      if (error != SetError::NONE)
        return false;
    }
#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
    // Stored before used, like the zone, which stays in force if storing these fails.
    if (has_ntp) {
      ntp_error = this->ntp_servers_->configure(ntp_list_given ? ntp_list : this->ntp_servers_->servers(),
                                                ntp_fallback_given ? ntp_fallback : this->ntp_servers_->fallback());
      if (ntp_error != ntp_servers::SetError::NONE)
        return false;
    }
#endif
    // After the zone, which the device may still refuse; the clock cannot be put back.
    if (has_time) {
      error = settings->set_clock(seconds);
      if (error != SetError::NONE)
        return false;
    }
    body = time_json_(*settings);
    return true;
  });
  if (!changed) {
#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
    if (ntp_error != ntp_servers::SetError::NONE) {
      const bool failed = ntp_error == ntp_servers::SetError::NOT_STORED;
      this->send_error_(request, failed ? 500 : 422, ntp_servers::set_error_text(ntp_error).c_str());
      return;
    }
#endif
    // No error means the loop task never took the job: nothing changed.
    if (error == SetError::NONE) {
      this->send_error_(request, 503, "Device busy");
    } else {
      const bool failed = error == SetError::NOT_STORED || error == SetError::CLOCK_NOT_SET;
      this->send_error_(request, failed ? 500 : 422, timezone_settings::set_error_text(error));
    }
    return;
  }
  request->send(200, "application/json", body.c_str());
}

#ifdef USE_WEB_DEVICE_DASHBOARD_NTP
// The body's `ntp`: which of its keys it has and what they hold. Answers 400 or 422 itself when
// it is malformed or the servers are refused.
bool WebDeviceDashboard::read_ntp_(AsyncWebServerRequest *request, JsonVariant ntp, std::vector<std::string> &list,
                                   bool &list_given, bool &fallback, bool &fallback_given) {
  if (!ntp.is<JsonObject>()) {
    this->send_error_(request, 400, "'ntp' must be an object");
    return false;
  }
  JsonVariant servers = ntp["servers"];
  JsonVariant use_fallback = ntp["fallback"];
  if (servers.isUnbound() && use_fallback.isUnbound()) {
    this->send_error_(request, 400, "'ntp' needs 'servers' or 'fallback'");
    return false;
  }
  list_given = !servers.isUnbound();
  if (list_given) {
    if (!servers.is<JsonArray>()) {
      this->send_error_(request, 400, "'ntp.servers' must be a list of strings");
      return false;
    }
    for (JsonVariant server : servers.as<JsonArray>()) {
      if (!server.is<const char *>()) {
        this->send_error_(request, 400, "'ntp.servers' must be a list of strings");
        return false;
      }
      // Straight to std::string: a NUL decoded from "\u0000" is a character the check refuses.
      list.push_back(server.as<std::string>());
    }
  }
  fallback_given = !use_fallback.isUnbound();
  if (fallback_given && !use_fallback.is<bool>()) {
    this->send_error_(request, 400, "'ntp.fallback' must be true or false");
    return false;
  }
  fallback = fallback_given && use_fallback.as<bool>();
  size_t item, first;
  if (const auto error = ntp_servers::NTPServers::check_servers(list, item, first);
      error != ntp_servers::SetError::NONE) {
    this->send_error_(request, 422, ntp_servers::set_error_text(error, item, first).c_str());
    return false;
  }
  return true;
}
#endif
#endif  // USE_WEB_DEVICE_DASHBOARD_TIMEZONE

#ifdef USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS
// What entity_config's record gives the entity to show in place of its name, "" without one. Loop
// task: the records are its.
static std::string input_label(const binary_sensor::BinarySensor &sensor) {
  auto *keeper = config_json::global_config_json_keeper;
  auto *settings = keeper != nullptr ? keeper->get_settings("binary_sensor") : nullptr;
  if (settings == nullptr)
    return "";
  char buf[OBJECT_ID_MAX_LEN];
  return settings->get_label(sensor.get_object_id_to(buf).c_str());
}

// One configured slot as GET lists it and a save answers it.
void WebDeviceDashboard::write_virtual_input_(JsonObject entry, virtual_inputs::VirtualInputs *inputs, size_t slot) {
  const binary_sensor::BinarySensor *sensor = inputs->sensor(slot);
  const virtual_inputs::InputConfig &config = inputs->config(slot);
  char buf[OBJECT_ID_MAX_LEN];
  entry["slot"] = slot + 1;
  entry["object_id"] = sensor->get_object_id_to(buf).str();
  entry["name"] = sensor->get_name_progmem().ram_ref().str();
  entry["label"] = input_label(*sensor);
  entry["source"] = config.source;
  entry["on_delay"] = config.on_delay;
  entry["off_delay"] = config.off_delay;
  if (sensor->has_state()) {
    entry["state"] = sensor->state;
  } else {
    entry["state"] = nullptr;
  }
  entry["problem"] = inputs->problem(slot);
  // What a delete stops: the dashboard's confirmation names them.
  const virtual_inputs::SlotUsers users = inputs->users(slot);
  JsonObject used_by = entry["used_by"].to<JsonObject>();
  JsonArray rules = used_by["rules"].to<JsonArray>();
  for (const std::string &name : users.rules)
    rules.add(name);
  JsonArray relays = used_by["relays"].to<JsonArray>();
  for (const std::string &name : users.relays)
    relays.add(name);
}

// GET /api/device/virtual-inputs: the configured slots, numbered from 1 as their names are, and the
// inputs a slot may follow. Built on the loop task, which owns the slots and the labels.
void WebDeviceDashboard::handle_virtual_inputs_(AsyncWebServerRequest *request) {
  auto *inputs = this->virtual_inputs_;
  if (inputs == nullptr) {
    this->send_error_(request, 404, "No virtual inputs");
    return;
  }
  // Every input with its label and the rules on it, which nothing bounds: past what build_json
  // takes, so it goes out a chunk at a time.
  JsonDocument doc(this->json_allocator_());
  const bool read = this->run_on_loop_([&]() {
    JsonObject root = doc.to<JsonObject>();
    root["max_inputs"] = inputs->max_inputs();
    root["max_delay"] = virtual_inputs::MAX_DELAY_S;
    root["can_save"] = inputs->can_save() && inputs->file_loaded();
    JsonArray rows = root["inputs"].to<JsonArray>();
    for (size_t slot = 0; slot < inputs->max_inputs(); slot++) {
      if (inputs->configured(slot))
        write_virtual_input_(rows.add<JsonObject>(), inputs, slot);
    }
    JsonArray sources = root["sources"].to<JsonArray>();
    for (const auto *sensor : inputs->sources()) {
      JsonObject entry = sources.add<JsonObject>();
      char buf[OBJECT_ID_MAX_LEN];
      entry["object_id"] = sensor->get_object_id_to(buf).str();
      entry["name"] = sensor->get_name_progmem().ram_ref().str();
      entry["label"] = input_label(*sensor);
    }
    return true;
  });
  if (!read) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  this->send_doc_(request, doc);
}

// POST /api/device/virtual-inputs/save: {"slot": N, "source": "input_1", "on_delay": s, "off_delay": s}.
// Without `slot` it takes slot_for_new(), the lowest free one nothing names; a delay left out is 0
// on a new slot and kept on one in use. No confirmation: it is undone the same way. The source
// check and the write go over to the loop task together, and the answer is the slot as it now
// stands.
void WebDeviceDashboard::handle_virtual_inputs_save_(AsyncWebServerRequest *request) {
  auto *inputs = this->virtual_inputs_;
  if (inputs == nullptr) {
    this->send_error_(request, 404, "No virtual inputs");
    return;
  }
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  if (!this->check_virtual_inputs_writable_(request))
    return;
  // isUnbound(), not isNull(): an explicit null is a key the caller wrote, and a bad one.
  const bool has_slot = !doc["slot"].isUnbound();
  size_t slot = 0;
  if (has_slot && !this->read_virtual_slot_(request, doc["slot"], slot))
    return;
  JsonVariant source_value = doc["source"];
  if (!source_value.is<const char *>() || source_value.as<JsonString>().size() == 0) {
    this->send_error_(request, 400, "'source' must be the object id of an input");
    return;
  }
  const std::string source = source_value.as<std::string>();
  uint32_t delays[2] = {0, 0};
  bool has_delay[2] = {false, false};
  static const char *const DELAY_KEYS[2] = {"on_delay", "off_delay"};
  for (size_t i = 0; i < 2; i++) {
    has_delay[i] = !doc[DELAY_KEYS[i]].isUnbound();
    if (has_delay[i] && !virtual_inputs::parse_delay(doc[DELAY_KEYS[i]], delays[i])) {
      this->send_error_(request, 400,
                        str_sprintf("'%s' must be a whole number of seconds from 0 to %u", DELAY_KEYS[i],
                                    static_cast<unsigned>(virtual_inputs::MAX_DELAY_S))
                            .c_str());
      return;
    }
  }
  int code = 0;
  std::string why;
  std::string body;
  size_t index = slot;
  const bool stored = this->run_on_loop_([&]() {
    // The request first: one naming no input is a 400 whatever room is left.
    switch (inputs->check_source(source)) {
      case virtual_inputs::SourceCheck::OK:
        break;
      case virtual_inputs::SourceCheck::MISSING:
        code = 400;
        why = str_sprintf("'%s' is not an input", source.c_str());
        return false;
      case virtual_inputs::SourceCheck::VIRTUAL:
        code = 400;
        why = str_sprintf("'%s' is a virtual input; the source must be a physical one", source.c_str());
        return false;
    }
    if (!has_slot) {
      const int free = inputs->slot_for_new();
      if (free < 0) {
        code = 409;
        why = str_sprintf("All %u virtual inputs are in use", static_cast<unsigned>(inputs->max_inputs()));
        return false;
      }
      index = static_cast<size_t>(free);
    }
    const bool created = !inputs->configured(index);
    virtual_inputs::InputConfig config = inputs->config(index);
    config.source = source;
    if (has_delay[0])
      config.on_delay = delays[0];
    if (has_delay[1])
      config.off_delay = delays[1];
    if (!inputs->save(index, config)) {
      code = 500;
      why = "The virtual inputs were not written";
      return false;
    }
    const std::string message =
        str_sprintf("Virtual input %u %s", static_cast<unsigned>(index) + 1, created ? "created" : "saved");
    body = json::build_json([&](JsonObject root) {
      root["success"] = true;
      root["message"] = message;
      write_virtual_input_(root["input"].to<JsonObject>(), inputs, index);
    });
    return true;
  });
  if (!stored) {
    // No code means the loop task never took the job: nothing was saved.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  ESP_LOGI(TAG, "Saved virtual input %u over the API", static_cast<unsigned>(index) + 1);
  request->send(200, "application/json", body.c_str());
}

// POST /api/device/virtual-inputs/delete: {"slot": N}. The slot goes back to the pool, hidden, its
// label and the bindings to it with it; a rule that names it stops until the slot is set up again.
void WebDeviceDashboard::handle_virtual_inputs_delete_(AsyncWebServerRequest *request) {
  auto *inputs = this->virtual_inputs_;
  if (inputs == nullptr) {
    this->send_error_(request, 404, "No virtual inputs");
    return;
  }
  JsonDocument doc;
  if (!this->read_json_body_(request, doc))
    return;
  if (!this->check_virtual_inputs_writable_(request))
    return;
  size_t slot;
  if (!this->read_virtual_slot_(request, doc["slot"], slot))
    return;
  int code = 0;
  std::string why;
  const bool removed = this->run_on_loop_([&]() {
    if (!inputs->configured(slot)) {
      code = 409;
      why = str_sprintf("Virtual input %u is free", static_cast<unsigned>(slot) + 1);
      return false;
    }
    if (!inputs->remove(slot)) {
      code = 500;
      why = "The virtual inputs were not written";
      return false;
    }
    return true;
  });
  if (!removed) {
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  ESP_LOGI(TAG, "Deleted virtual input %u over the API", static_cast<unsigned>(slot) + 1);
  this->send_success_(request, str_sprintf("Virtual input %u deleted", static_cast<unsigned>(slot) + 1).c_str());
}

// A partition that did not mount or a file that did not load: a save or a delete would keep
// nothing, or write over what a person has to fix, so it is refused up front.
bool WebDeviceDashboard::check_virtual_inputs_writable_(AsyncWebServerRequest *request) {
  if (!this->virtual_inputs_->can_save()) {
    this->send_error_(request, 503, "Virtual input storage unavailable");
    return false;
  }
  if (!this->virtual_inputs_->file_loaded()) {
    this->send_error_(request, 503, "The virtual inputs file did not load; fix it and reboot");
    return false;
  }
  return true;
}

bool WebDeviceDashboard::read_virtual_slot_(AsyncWebServerRequest *request, JsonVariant value, size_t &slot) {
  const int max = static_cast<int>(this->virtual_inputs_->max_inputs());
  if (!value.is<int>() || value.as<int>() < 1 || value.as<int>() > max) {
    this->send_error_(request, 400, str_sprintf("'slot' must be a number from 1 to %d", max).c_str());
    return false;
  }
  slot = static_cast<size_t>(value.as<int>() - 1);
  return true;
}
#endif  // USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS

#ifdef USE_WEB_DEVICE_DASHBOARD_METER
static void write_transformer(JsonObject out, const meter_settings::MeterSettings::Setting &setting) {
  out["turns"] = setting.turns;
  out["phase_shift"] = setting.phase_shift;
  out["pga"] = meter_settings::pga_name(setting.pga);
}

// What GET answers, and a save or a reset after it. Loop task: the settings are its.
static std::string meter_json(meter_settings::MeterSettings *meter) {
  return json::build_json([meter](JsonObject root) {
    JsonArray phases = root["phases"].to<JsonArray>();
    for (uint8_t phase = 0; phase < meter_settings::PHASES; phase++) {
      if (!meter->has_phase(phase))
        continue;
      JsonObject entry = phases.add<JsonObject>();
      entry["phase"] = std::string(1, meter_settings::phase_letter(phase));
      write_transformer(entry, meter->active(phase));
      write_transformer(entry["defaults"].to<JsonObject>(), meter->defaults(phase));
      entry["stored"] = meter->stored(phase);
      entry["applied"] = meter->applied(phase);
    }
    JsonObject limits = root["limits"].to<JsonObject>();
    limits["turns_max"] = static_cast<uint32_t>(meter_settings::MAX_TURNS);
    limits["phase_shift_max"] = meter->max_phase_shift();
    root["can_save"] = meter->can_save() && meter->file_loaded();
  });
}

// A setting the chip cannot run is the request's fault; a meter that failed or a write that did not
// take is the device's.
static int meter_status(meter_settings::MeterSettings::Result result) {
  using Result = meter_settings::MeterSettings::Result;
  switch (result) {
    case Result::OK:
      return 200;
    case Result::REFUSED:
      return 400;
    case Result::UNAVAILABLE:
      return 503;
    case Result::FAILED:
    default:
      return 500;
  }
}

// GET /api/device/meter: every phase of the meter with a current transformer, as in force and as
// the YAML has it.
void WebDeviceDashboard::handle_meter_(AsyncWebServerRequest *request) {
  auto *meter = this->meter_settings_;
  if (meter == nullptr) {
    this->send_error_(request, 404, "No meter settings");
    return;
  }
  std::string body;
  if (!this->run_on_loop_([&]() {
        body = meter_json(meter);
        return true;
      })) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  request->send(200, "application/json", body.c_str());
}

bool WebDeviceDashboard::read_meter_request_(AsyncWebServerRequest *request, JsonDocument &doc, uint8_t &phase) {
  if (this->meter_settings_ == nullptr) {
    this->send_error_(request, 404, "No meter settings");
    return false;
  }
  if (!this->read_json_body_(request, doc))
    return false;
  // A change that could not be kept is refused up front, as a virtual input's is.
  if (!this->meter_settings_->can_save()) {
    this->send_error_(request, 503, "Meter settings storage unavailable");
    return false;
  }
  // Left for a person to fix: a write would replace the calibration it holds.
  if (!this->meter_settings_->file_loaded()) {
    this->send_error_(request, 503, "meter.json did not load whole; fix it and reboot");
    return false;
  }
  if (!meter_settings::parse_phase(doc["phase"].as<const char *>(), phase)) {
    this->send_error_(request, 400, "'phase' must be A, B or C");
    return false;
  }
  return true;
}

// POST /api/device/meter/save: {"phase": "A", "turns": 2500, "phase_shift": 0.1, "pga": "4x"}, any of
// the three. Written to the chip, and kept only once the chip took it; the answer is GET's.
void WebDeviceDashboard::handle_meter_save_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  uint8_t phase;
  if (!this->read_meter_request_(request, doc, phase))
    return;
  // isUnbound(), not isNull(): an explicit null is a key the caller wrote, and a bad one.
  meter_settings::PhaseRecord update;
  if (!doc["turns"].isUnbound()) {
    if (!doc["turns"].is<float>()) {
      this->send_error_(request, 400,
                        str_sprintf("'turns' must be above 0 and at most %.0f", meter_settings::MAX_TURNS).c_str());
      return;
    }
    update.turns = doc["turns"].as<float>();
  }
  if (!doc["phase_shift"].isUnbound()) {
    if (!doc["phase_shift"].is<float>()) {
      this->send_error_(request, 400, "'phase_shift' must be a number of degrees");
      return;
    }
    update.phase_shift = doc["phase_shift"].as<float>();
  }
  if (!doc["pga"].isUnbound()) {
    uint8_t pga;
    if (!meter_settings::parse_pga(doc["pga"].as<const char *>(), pga)) {
      this->send_error_(request, 400, "'pga' must be auto, 1x, 2x or 4x");
      return;
    }
    update.pga = pga;
  }
  auto *meter = this->meter_settings_;
  std::string why;
  std::string body;
  int code = 0;
  const bool saved = this->run_on_loop_([&]() {
    code = meter_status(meter->change(phase, update, &why));
    if (code != 200)
      return false;
    body = meter_json(meter);
    return true;
  });
  if (!saved) {
    // No code means the loop task never took the job: nothing was changed.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  ESP_LOGI(TAG, "Saved meter phase %c over the API", meter_settings::phase_letter(phase));
  request->send(200, "application/json", body.c_str());
}

// POST /api/device/meter/reset: {"phase": "A"}. The phase's record goes, and its YAML values are
// written to the chip; the answer is GET's.
void WebDeviceDashboard::handle_meter_reset_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  uint8_t phase;
  if (!this->read_meter_request_(request, doc, phase))
    return;
  auto *meter = this->meter_settings_;
  std::string why;
  std::string body;
  int code = 0;
  const bool reset = this->run_on_loop_([&]() {
    code = meter_status(meter->reset(phase, &why));
    if (code != 200)
      return false;
    body = meter_json(meter);
    return true;
  });
  if (!reset) {
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : why.c_str());
    return;
  }
  ESP_LOGI(TAG, "Reset meter phase %c over the API", meter_settings::phase_letter(phase));
  request->send(200, "application/json", body.c_str());
}
#endif  // USE_WEB_DEVICE_DASHBOARD_METER

#ifdef USE_CONFIG_JSON
// @p extra adds what one kind of entity has besides, given the entry and the entity.
template<typename T, typename F>
static void write_entity_index(JsonObject root, config_json::SettingsBaseJson *settings, const T &entities, F &&extra) {
  JsonArray list = root[settings->get_key()].to<JsonArray>();
  for (auto *obj : entities) {
    // entity_config does not take these: no record could reach them.
    if (obj->is_internal() || obj->get_entity_category() == ENTITY_CATEGORY_CONFIG)
      continue;
    char buf[OBJECT_ID_MAX_LEN];
    const StringRef object_id = obj->get_object_id_to(buf);
    JsonObject entry = list.add<JsonObject>();
    entry["source_name"] = object_id.str();
    entry["name"] = obj->get_name_progmem().ram_ref().str();
    entry["label"] = settings->get_label(object_id.c_str());
    extra(entry, obj);
  }
}

// GET /api/device/entities: object_id (the settings key), name and label of every entity
// that has a settings type. The web_server REST and SSE address entities by name.
void WebDeviceDashboard::handle_entities_(AsyncWebServerRequest *request) {
  auto *keeper = config_json::global_config_json_keeper;
  // The labels are in the records, which belong to the loop task: built there, as the
  // entity-settings read is.
  std::string json;
  const bool read = this->run_on_loop_([&]() {
    JsonDocument doc;
    JsonObject root = doc.to<JsonObject>();
    if (keeper != nullptr) {
      for (auto *settings : keeper->settings()) {
        const char *key = settings->get_key();
#ifdef USE_SWITCH
        if (strcmp(key, "switch") == 0)
          write_entity_index(root, settings, App.get_switches(), [](JsonObject, const switch_::Switch *) {});
#endif
#ifdef USE_BINARY_SENSOR
        if (strcmp(key, "binary_sensor") == 0) {
#ifdef USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS
          // A virtual input takes a label and no inversion.
          write_entity_index(root, settings, App.get_binary_sensors(),
                             [this](JsonObject entry, const binary_sensor::BinarySensor *sensor) {
                               if (this->virtual_inputs_ != nullptr && this->virtual_inputs_->is_virtual_input(sensor))
                                 entry["virtual"] = true;
                             });
#else
          write_entity_index(root, settings, App.get_binary_sensors(),
                             [](JsonObject, const binary_sensor::BinarySensor *) {});
#endif
        }
#endif
      }
    }
    serializeJson(doc, json);
    return true;
  });
  if (!read) {
    this->send_error_(request, 503, "Device busy");
    return;
  }
  request->send(200, "application/json", json.c_str());
}

// GET /api/device/entity-settings?type=switch[&source_name=relay_1]
void WebDeviceDashboard::handle_entity_settings_get_(AsyncWebServerRequest *request) {
  auto *keeper = config_json::global_config_json_keeper;
  if (keeper == nullptr) {
    this->send_error_(request, 503, "Config JSON keeper not available");
    return;
  }
  if (!request->hasParam("type")) {
    this->send_error_(request, 400, "Query parameter 'type' is required");
    return;
  }
  const std::string type = request->getParam("type")->value();
  const bool one = request->hasParam("source_name");
  const std::string source_name = one ? request->getParam("source_name")->value() : std::string();

  // The record list belongs to the loop task — a settings row on the display appends to it —
  // and this runs on the HTTP server's. The whole response is built there: a record read here
  // could be one the menu has just reallocated away.
  std::string json;
  int code = 0;
  const char *message = nullptr;
  const bool read = this->run_on_loop_([&]() {
    auto *settings = keeper->get_settings(type.c_str());
    if (settings == nullptr) {
      code = 404;
      message = "Settings type not found";
      return false;
    }
    JsonDocument doc;
    JsonObject root = doc.to<JsonObject>();
    root["type"] = type;
    if (one) {
      settings->write_json_single(root, config_json::SETTINGS_FILE_VERSION, source_name.c_str());
    } else {
      settings->write_json(root, config_json::SETTINGS_FILE_VERSION);
    }
    serializeJson(doc, json);
    return true;
  });

  if (!read) {
    // No code means the loop task never took the job: there is nothing to answer with.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : message);
    return;
  }
  request->send(200, "application/json", json.c_str());
}

// POST {"type": ..., "source_name": ..., "settings": {...}} or {"type", "source_name", "action": "delete"}.
void WebDeviceDashboard::handle_entity_settings_set_(AsyncWebServerRequest *request) {
  if (!this->require_json_(request))
    return;
  if (this->body_too_large_) {
    this->send_error_(request, 413, "Request body over 4 KiB");
    return;
  }
  auto *keeper = config_json::global_config_json_keeper;
  if (keeper == nullptr) {
    this->send_error_(request, 503, "Config JSON keeper not available");
    return;
  }
  // Asked here as well as on the loop task below, where the answer is the one that counts:
  // a device that cannot write has nothing to say about the rest of the request.
  if (!keeper->can_save()) {
    this->send_error_(request, 503, "Settings storage unavailable");
    return;
  }
  JsonDocument doc = json::parse_json(this->body_);
  if (doc.isNull() || !doc.is<JsonObject>()) {
    this->send_error_(request, 400, "Invalid JSON");
    return;
  }
  const char *type = doc["type"];
  if (type == nullptr || strlen(type) == 0) {
    this->send_error_(request, 400, "'type' is required");
    return;
  }
  // A scalar here reads as an empty object further down, which would silently save the
  // record with every field at its default. isUnbound(), not isNull(): an explicit null is a
  // value the caller wrote, not a key left out.
  if (!doc["settings"].isUnbound() && !doc["settings"].is<JsonObject>()) {
    this->send_error_(request, 400, "'settings' must be an object");
    return;
  }
  const char *action = doc["action"];
  // Anything else here is a typo, not an update: the caller asked for something this API
  // does not have.
  if (!doc["action"].isUnbound() && (action == nullptr || strcmp(action, "delete") != 0)) {
    this->send_error_(request, 400, "'action' must be 'delete'");
    return;
  }

  // The record list, the keeper's save timer and the entities all belong to the loop task —
  // the display menu walks the same vector on every redraw — and this runs on the HTTP
  // server's. The check and the write go over together: split, the answer would describe a
  // device that had already moved on. `doc` outlives the call because run_on_loop blocks.
  int code = 0;
  const char *message = nullptr;
  std::string conflict;
  const bool wrote = this->run_on_loop_([&]() {
    auto *settings = keeper->get_settings(type);
    if (settings == nullptr) {
      code = 404;
      message = "Settings type not found";
      return false;
    }
    // Asked before anything is applied: an accepted change that only lives in RAM would be
    // gone at the next reboot, and the device would have answered that it had kept it.
    if (!keeper->can_save()) {
      code = 503;
      message = "Settings storage unavailable";
      return false;
    }
    // Its file was there at boot and did not load: writing it would drop every record it holds.
    if (!keeper->file_loaded(settings)) {
      code = 503;
      message = "The settings file did not load at boot";
      return false;
    }
    if (action != nullptr) {
      void *record = settings->can_delete(doc.as<JsonObject>());
      if (record == nullptr) {
        code = 400;
        message = "Cannot delete: record not found";
        return false;
      }
      if (settings->delete_record(record))
        keeper->save(type);
      message = "Entity was removed";
      return true;
    }
    if (settings->update_record_from_json(doc.as<JsonObject>()) == nullptr) {
      conflict = settings->conflict();
      code = conflict.empty() ? 400 : 409;
      message = conflict.empty() ? "Failed to update settings record" : conflict.c_str();
      return false;
    }
    keeper->save(type);
    ESP_LOGI(TAG, "Entity settings updated for type '%s'", type);
    // The whole type, not the record just written: applying one is the settings type's own
    // business and nothing here knows which entities a record reaches.
    settings->apply();
    message = "Settings updated";
    return true;
  });

  if (!wrote) {
    // No code means the loop task never took the job: nothing was changed and nothing will be.
    this->send_error_(request, code == 0 ? 503 : code, code == 0 ? "Device busy" : message);
    return;
  }
  this->send_success_(request, message);
}

// GET /api/device/entity-settings-meta: the form fields per settings type.
void WebDeviceDashboard::handle_entity_settings_meta_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  JsonObject types = root["settings"].to<JsonObject>();
  auto *keeper = config_json::global_config_json_keeper;
  if (keeper != nullptr) {
    for (auto *settings : keeper->settings()) {
      JsonObject type_obj = types[settings->get_key()].to<JsonObject>();
      settings->write_settings_meta(type_obj);
    }
  }
  std::string json;
  serializeJson(doc, json);
  request->send(200, "application/json", json.c_str());
}
#endif  // USE_CONFIG_JSON

}  // namespace esphome::web_device_dashboard
