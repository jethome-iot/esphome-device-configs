#pragma once

// Host stand-in for upstream's MQTTClientComponent, which builds for ESP platforms and LibreTiny
// only. It keeps upstream's setters, getters and the rules a component under test depends on
// (the topic prefix, discovery info, availability, additive callbacks, the resend pass), and
// replaces the broker with drivers a test calls. Nothing opens a socket.

#include "esphome/core/defines.h"

#ifdef USE_MQTT

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "esphome/components/json/json_util.h"
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "mqtt_backend.h"

namespace esphome::mqtt {

using mqtt_on_connect_callback_t = std::function<void(bool session_present)>;
using mqtt_on_disconnect_callback_t = std::function<void(MQTTClientDisconnectReason reason)>;
// Upstream's, which static_asserts this length.
static constexpr size_t MQTT_DEFAULT_TOPIC_MAX_LEN = 248;

// Upstream's subscription types (mqtt_client.h): a topic rebuilt from its source when needed, and
// a callback stored inline when it fits a pointer, boxed on the heap otherwise.
using mqtt_subscription_callback_t = Callback<void(const std::string &, const std::string &)>;
using mqtt_topic_builder_t = StringRef (*)(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> buf);

struct MQTTTopicSource {
  mqtt_topic_builder_t builder;
  const void *context;
  StringRef build(std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> buf) const { return this->builder(this->context, buf); }
};

struct MQTTSubscription {
  MQTTTopicSource topic;
  mqtt_subscription_callback_t callback;
  uint32_t resubscribe_timeout;
  uint8_t qos;
  bool subscribed;
  bool boxed;
  bool removed;
};

inline StringRef static_topic_builder(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> /*buf*/) {
  return StringRef(static_cast<const char *>(context));
}
// A distinct function, so its address marks the topics to free.
inline StringRef copied_topic_builder(const void *context, std::span<char, MQTT_DEFAULT_TOPIC_MAX_LEN> /*buf*/) {
  return StringRef(static_cast<const char *>(context));
}
inline MQTTTopicSource static_topic(const char *topic) { return {static_topic_builder, topic}; }

// A subscription's topic as a string, for a test to compare.
inline std::string topic_of(const MQTTSubscription &subscription) {
  char buf[MQTT_DEFAULT_TOPIC_MAX_LEN];
  return subscription.topic.build(buf).str();
}

struct MQTTCredentials {
  std::string address;
  uint16_t port;
  std::string username;
  std::string password;
  std::string client_id;
  bool clean_session;
};

struct Availability {
  std::string topic;
  std::string payload_available;
  std::string payload_not_available;
};

enum MQTTDiscoveryUniqueIdGenerator {
  MQTT_LEGACY_UNIQUE_ID_GENERATOR = 0,
  MQTT_MAC_ADDRESS_UNIQUE_ID_GENERATOR,
};

enum MQTTDiscoveryObjectIdGenerator {
  MQTT_NONE_OBJECT_ID_GENERATOR = 0,
  MQTT_DEVICE_NAME_OBJECT_ID_GENERATOR,
};

struct MQTTDiscoveryInfo {
  std::string prefix;
  bool retain;
  bool discover_ip;
  bool clean;
  MQTTDiscoveryUniqueIdGenerator unique_id_generator;
  MQTTDiscoveryObjectIdGenerator object_id_generator;
};

class MQTTComponent;
class MQTTClientComponent;

inline MQTTClientComponent *global_mqtt_client = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Upstream's ESP32 backend paces SUBSCRIBEs so the retained messages they bring fit its inbound
// event pool: MQTT_EVENT_POOL_SIZE and subscribe_fits() with INBOUND_SLOTS_PER_SUBSCRIBE, from
// mqtt_backend_esp32.h and mqtt_subscription_fingerprint.h.
static constexpr size_t MQTT_EVENT_POOL_SIZE = 31;
static constexpr size_t INBOUND_SLOTS_PER_SUBSCRIBE = 2;
constexpr bool subscribe_fits(uint16_t sent, uint16_t answered, size_t free_slots,
                              size_t slots_per_subscribe = INBOUND_SLOTS_PER_SUBSCRIBE) {
  const auto diff = static_cast<int16_t>(sent - answered);
  const size_t unanswered = diff > 0 ? diff : 0;
  return (unanswered + 1) * slots_per_subscribe <= free_slots;
}

// Upstream's topic_match (mqtt_topic_match.h): `+` and `#` match, except at the top level of a
// `$` topic, and an exhausted topic fails before `#` is looked at, so `a/#` misses `a` there
// although MQTT 3.1.1 counts zero levels. The stand-in keeps that, as the device does.
inline bool topic_match(const char *message, const char *subscription) {
  bool wildcards = *message != '$';
  while (*message != '\0' && *subscription != '\0') {
    if (wildcards && *subscription == '#')
      return true;
    if (wildcards && *subscription == '+') {
      subscription++;
      while (*message != '\0' && *message != '/')
        message++;
      continue;
    }
    if (*message != *subscription)
      return false;
    wildcards |= *subscription == '/';
    message++;
    subscription++;
  }
  return *message == *subscription;
}

class MQTTClientComponent : public Component {
 public:
  // What a publish carried, in the order the client was asked.
  struct Published {
    std::string topic;
    std::string payload;
    uint8_t qos;
    bool retain;
  };

  // Upstream's default client id: the node name, '-', the MAC.
  MQTTClientComponent() {
    global_mqtt_client = this;
    char mac[MAC_ADDRESS_BUFFER_SIZE];
    get_mac_address_into_buffer(mac);
    const StringRef &name = App.get_name();
    char client_id[MAX_NAME_WITH_SUFFIX_SIZE];
    const size_t len = make_name_with_suffix_to(client_id, sizeof(client_id), name.c_str(), name.size(), '-', mac,
                                                MAC_ADDRESS_BUFFER_SIZE - 1);
    this->credentials_.client_id.assign(client_id, len);
  }
  // What upstream's unsubscribe() frees, for every entry still in the list.
  ~MQTTClientComponent() {
    for (MQTTSubscription &subscription : this->subscriptions_)
      subscription.removed = true;
    this->erase_removed_subscriptions_();
  }
  // The entries own their copied topics and boxed callbacks: one owner only.
  MQTTClientComponent(const MQTTClientComponent &) = delete;
  MQTTClientComponent &operator=(const MQTTClientComponent &) = delete;

  void set_last_will(MQTTMessage &&message) {
    this->last_will_ = std::move(message);
    this->recalculate_availability_();
  }
  // Upstream's (mqtt_client.cpp) leaves the availability as it was, unlike the other two.
  void disable_last_will() { this->last_will_.topic = ""; }
  void set_birth_message(MQTTMessage &&message) {
    this->birth_message_ = std::move(message);
    this->recalculate_availability_();
  }
  void disable_birth_message() {
    this->birth_message_.topic = "";
    this->recalculate_availability_();
  }
  void set_shutdown_message(MQTTMessage &&message) { this->shutdown_message_ = std::move(message); }
  void disable_shutdown_message() {
    this->shutdown_message_.topic = "";
    this->recalculate_availability_();
  }
  void set_keep_alive(uint16_t keep_alive_s) { this->keep_alive_s_ = keep_alive_s; }

  void set_discovery_info(std::string &&prefix, MQTTDiscoveryUniqueIdGenerator unique_id_generator,
                          MQTTDiscoveryObjectIdGenerator object_id_generator, bool retain, bool discover_ip,
                          bool clean = false) {
    this->discovery_info_.prefix = std::move(prefix);
    this->discovery_info_.discover_ip = discover_ip;
    this->discovery_info_.unique_id_generator = unique_id_generator;
    this->discovery_info_.object_id_generator = object_id_generator;
    this->discovery_info_.retain = retain;
    this->discovery_info_.clean = clean;
    this->discovery_info_calls_++;
  }
  const MQTTDiscoveryInfo &get_discovery_info() const { return this->discovery_info_; }
  void disable_discovery() {
    this->discovery_info_ = MQTTDiscoveryInfo{
        .prefix = "",
        .retain = false,
        .discover_ip = false,
        .clean = false,
        .unique_id_generator = MQTT_LEGACY_UNIQUE_ID_GENERATOR,
        .object_id_generator = MQTT_NONE_OBJECT_ID_GENERATOR,
    };
    this->disable_discovery_calls_++;
  }
  bool is_discovery_enabled() const { return !this->discovery_info_.prefix.empty(); }
  bool is_discovery_ip_enabled() const { return this->discovery_info_.discover_ip; }
  const Availability &get_availability() { return this->availability_; }

  // Upstream's: taken as it is; codegen passes the node name when the MAC suffix is on.
  void set_topic_prefix(std::string topic_prefix) { this->topic_prefix_ = std::move(topic_prefix); }
  const std::string &get_topic_prefix() const { return this->topic_prefix_; }

  void set_log_message_template(MQTTMessage &&message) { this->log_message_ = std::move(message); }
  void set_log_level(int level) { this->log_level_ = level; }
  void disable_log_message() { this->log_message_.topic = ""; }
  bool is_log_message_enabled() const { return !this->log_message_.topic.empty(); }

  // As upstream: kept in the list for every connect, and sent at once while connected if the
  // pool has room, else by a later loop pass. A callback that fits a pointer is stored inline, a
  // larger one boxed; a string topic is copied.
  template<typename F> void subscribe(MQTTTopicSource topic, F &&callback, uint8_t qos = 0) {
    constexpr bool boxed = !mqtt_subscription_callback_t::fits_inline<F>();
    this->subscriptions_.push_back(MQTTSubscription{
        .topic = topic,
        .callback = boxed ? mqtt_subscription_callback_t::create_boxed(std::forward<F>(callback))
                          : mqtt_subscription_callback_t::create(std::forward<F>(callback)),
        .resubscribe_timeout = 0,
        .qos = qos,
        .subscribed = false,
        .boxed = boxed,
        .removed = false,
    });
    this->resubscribe_subscription_(this->subscriptions_.back());
  }
  template<typename F> void subscribe(const std::string &topic, F &&callback, uint8_t qos = 0) {
    char *copy = new char[topic.size() + 1];  // NOLINT(cppcoreguidelines-owning-memory)
    std::memcpy(copy, topic.c_str(), topic.size() + 1);
    this->subscribe(MQTTTopicSource{copied_topic_builder, copy}, std::forward<F>(callback), qos);
  }
  template<typename F> void subscribe_json(const std::string &topic, F &&callback, uint8_t qos = 0) {
    this->subscribe(
        topic,
        [callback = std::forward<F>(callback)](const std::string &t, const std::string &payload) {
          json::parse_json(payload, [&t, &callback](JsonObject root) -> bool {
            callback(t, root);
            return true;
          });
        },
        qos);
  }
  // As upstream: every entry of the topic goes, a command topic's too. A callback may be
  // running; the outermost delivery erases them once it returns.
  void unsubscribe(const std::string &topic) {
    for (MQTTSubscription &subscription : this->subscriptions_) {
      if (topic_of(subscription) == topic)
        subscription.removed = true;
    }
    if (this->dispatching_) {
      this->removed_while_dispatching_ = true;
    } else {
      this->erase_removed_subscriptions_();
    }
  }

  // As upstream: nothing goes out while disconnected, and the caller is told so.
  bool publish(const char *topic, const char *payload, size_t payload_length, uint8_t qos = 0, bool retain = false) {
    if (!this->is_connected() || this->fail_publishes)
      return false;
    this->published.push_back(Published{topic, std::string(payload, payload_length), qos, retain});
    // A broker hands a client its own message on a topic it subscribes to.
    if (this->broker_sends_(topic))
      this->echoes_.push_back(this->published.back());
    return true;
  }
  bool publish(const std::string &topic, const std::string &payload, uint8_t qos = 0, bool retain = false) {
    return this->publish(topic.c_str(), payload.data(), payload.size(), qos, retain);
  }
  bool publish(const std::string &topic, const char *payload, size_t payload_length, uint8_t qos = 0,
               bool retain = false) {
    return this->publish(topic.c_str(), payload, payload_length, qos, retain);
  }
  bool publish(const MQTTMessage &message) {
    return this->publish(message.topic.c_str(), message.payload.c_str(), message.payload.size(), message.qos,
                         message.retain);
  }
  bool publish_json(const char *topic, const json::json_build_t &f, uint8_t qos = 0, bool retain = false) {
    auto message = json::build_json(f);
    return this->publish(topic, message.c_str(), message.size(), qos, retain);
  }
  bool publish_json(const std::string &topic, const json::json_build_t &f, uint8_t qos = 0, bool retain = false) {
    return this->publish_json(topic.c_str(), f, qos, retain);
  }

  void setup() override {
    if (this->enable_on_boot_)
      this->enable();
  }
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_reboot_timeout(uint32_t reboot_timeout) { this->reboot_timeout_ = reboot_timeout; }
  void register_mqtt_component(MQTTComponent *component) { this->children_.push_back(component); }

  bool is_connected() const { return this->connected_; }
  void set_enable_on_boot(bool enable_on_boot) { this->enable_on_boot_ = enable_on_boot; }
  void enable() {
    this->enable_calls++;
    this->enabled_ = true;
  }
  void disable() {
    this->disable_calls++;
    this->enabled_ = false;
  }

  void set_broker_address(const std::string &address) { this->credentials_.address = address; }
  void set_broker_port(uint16_t port) { this->credentials_.port = port; }
  void set_username(const std::string &username) { this->credentials_.username = username; }
  void set_password(const std::string &password) { this->credentials_.password = password; }
  void set_client_id(const std::string &client_id) { this->credentials_.client_id = client_id; }
  void set_clean_session(const bool &clean_session) { this->credentials_.clean_session = clean_session; }
  // Additive, as upstream's: every caller's callback runs.
  void set_on_connect(mqtt_on_connect_callback_t &&callback) { this->on_connect_.push_back(std::move(callback)); }
  void set_on_disconnect(mqtt_on_disconnect_callback_t &&callback) {
    this->on_disconnect_.push_back(std::move(callback));
  }

  void set_publish_nan_as_none(bool publish_nan_as_none) { this->publish_nan_as_none_ = publish_nan_as_none; }
  bool is_publish_nan_as_none() const { return this->publish_nan_as_none_; }
  void set_wait_for_connection(bool wait_for_connection) { this->wait_for_connection_ = wait_for_connection; }

  // --- Test drivers, in place of the broker ---

  // The broker took the connection, in upstream's order: the callbacks run while the client
  // still reads as not connected, then it is connected, the subscriptions go out as far as the
  // pool has room and every child is due a resend.
  void connect_for_test(bool session_present = false) {
    this->backend_connect_for_test(session_present);
    this->take_connection_for_test();
  }
  // The two halves, apart when esp-mqtt reconnects on its own while the client's state machine
  // is still on its way back: the callbacks, then later the client calling it connected.
  void backend_connect_for_test(bool session_present = false) {
    this->connected_ = false;
    for (auto &callback : this->on_connect_)
      callback(session_present);
  }
  void take_connection_for_test();
  // The connection went, or never came: each disconnect callback hears the reason once, and every
  // subscription is due again, as upstream's start_dnslookup_() leaves them.
  void drop_for_test(MQTTClientDisconnectReason reason) {
    this->connected_ = false;
    this->echoes_.clear();
    for (MQTTSubscription &subscription : this->subscriptions_)
      subscription.subscribed = false;
    for (auto &callback : this->on_disconnect_)
      callback(reason);
  }
  // The broker answered every SUBSCRIBE sent so far; their retained messages, if any, the test
  // delivers itself.
  void answer_subscribes_for_test() { this->subacks_received_ = this->subscribes_sent_; }
  // A loop pass's subscribing, as upstream's resubscribe_subscriptions_(): each entry not yet
  // subscribed goes out while the pool has room. Returns how many went.
  size_t resubscribe_for_test() {
    const size_t before = this->sent_subscribes.size();
    for (MQTTSubscription &subscription : this->subscriptions_)
      this->resubscribe_subscription_(subscription);
    return this->sent_subscribes.size() - before;
  }
  // Loop passes, the broker answering between them, until the whole list is out.
  void settle_subscriptions_for_test() {
    while (this->connected_ && !this->all_subscribed_()) {
      this->answer_subscribes_for_test();
      if (this->resubscribe_for_test() == 0)
        break;
    }
  }
  bool can_subscribe() const {
    // Messages are delivered at once here, so no event holds a pool slot.
    return subscribe_fits(this->subscribes_sent_, this->subacks_received_, MQTT_EVENT_POOL_SIZE);
  }
  // A message on `topic`, if the broker sends it (see broker_sends_()), to every subscription that
  // matches it, its SUBSCRIBE sent or not, as upstream's on_message() matches. As upstream, indexed
  // with the count taken up front: a callback may subscribe, and the new entry waits for the next
  // message; one may unsubscribe, and the outermost delivery erases the entry after the last
  // callback. One over max_payload_size reaches none: upstream's message hook in setup() drops it
  // before on_message() and only logs.
  void deliver_for_test(const std::string &topic, const std::string &payload) {
    if (!this->broker_sends_(topic.c_str()))
      return;
#ifdef MQTT_MAX_PAYLOAD_SIZE
    if (payload.size() > MQTT_MAX_PAYLOAD_SIZE) {
      this->dropped_for_test++;
      return;
    }
#endif
    const bool outermost = !this->dispatching_;
    this->dispatching_ = true;
    const size_t count = this->subscriptions_.size();
    for (size_t i = 0; i < count; i++) {
      MQTTSubscription &subscription = this->subscriptions_[i];
      if (!subscription.removed && topic_match(topic.c_str(), topic_of(subscription).c_str()))
        subscription.callback.call(topic, payload);
    }
    if (!outermost)
      return;
    this->dispatching_ = false;
    if (this->removed_while_dispatching_) {
      this->removed_while_dispatching_ = false;
      this->erase_removed_subscriptions_();
    }
  }
  // The echoes the broker owes, delivered as the loop delivers inbound messages. Returns how many.
  size_t deliver_echoes_for_test() {
    std::vector<Published> due;
    due.swap(this->echoes_);
    for (const Published &message : due)
      this->deliver_for_test(message.topic, message.payload);
    return due.size();
  }
  // One loop pass: the echoes due, then upstream's resend work for at most 8 children. Returns
  // how many of both it ran.
  size_t process_resends_for_test();

  // --- Read-backs ---
  const MQTTCredentials &credentials() const { return this->credentials_; }
  const MQTTMessage &birth_message() const { return this->birth_message_; }
  const MQTTMessage &last_will() const { return this->last_will_; }
  const MQTTMessage &shutdown_message() const { return this->shutdown_message_; }
  const MQTTMessage &log_message() const { return this->log_message_; }
  bool enable_on_boot() const { return this->enable_on_boot_; }
  bool enabled() const { return this->enabled_; }
  uint32_t reboot_timeout() const { return this->reboot_timeout_; }
  const std::vector<MQTTSubscription> &subscriptions() const { return this->subscriptions_; }
  const std::vector<MQTTComponent *> &children() const { return this->children_; }
  size_t discovery_info_calls() const { return this->discovery_info_calls_; }
  size_t disable_discovery_calls() const { return this->disable_discovery_calls_; }
  size_t on_connect_callbacks() const { return this->on_connect_.size(); }
  size_t on_disconnect_callbacks() const { return this->on_disconnect_.size(); }

  int enable_calls{0};
  int disable_calls{0};
  std::vector<Published> published;
  // Every SUBSCRIBE that went to the broker, in order, over every connection.
  std::vector<std::string> sent_subscribes;
  // Messages dropped for being over max_payload_size.
  int dropped_for_test{0};
  // Makes every publish fail, as a full outbox does.
  bool fail_publishes{false};

 protected:
  // Only over a connection, and only on a topic a SUBSCRIBE that went out on it asks for: one still
  // waiting for room in the pool, or sent before a drop, brings nothing.
  bool broker_sends_(const char *topic) const {
    return this->connected_ && std::any_of(this->subscriptions_.begin(), this->subscriptions_.end(),
                                           [topic](const MQTTSubscription &subscription) {
                                             return subscription.subscribed && !subscription.removed &&
                                                    topic_match(topic, topic_of(subscription).c_str());
                                           });
  }
  void resubscribe_subscription_(MQTTSubscription &subscription) {
    if (subscription.subscribed || subscription.removed || !this->connected_ || !this->can_subscribe())
      return;
    subscription.subscribed = true;
    this->subscribes_sent_++;
    this->sent_subscribes.push_back(topic_of(subscription));
  }
  bool all_subscribed_() const {
    return std::all_of(this->subscriptions_.begin(), this->subscriptions_.end(),
                       [](const MQTTSubscription &s) { return s.subscribed || s.removed; });
  }
  void erase_removed_subscriptions_() {
    auto it = this->subscriptions_.begin();
    while (it != this->subscriptions_.end()) {
      if (it->removed) {
        if (it->boxed)
          it->callback.free_boxed();
        if (it->topic.builder == copied_topic_builder)
          delete[] static_cast<const char *>(it->topic.context);  // NOLINT(cppcoreguidelines-owning-memory)
        it = this->subscriptions_.erase(it);
      } else {
        ++it;
      }
    }
  }

  void recalculate_availability_() {
    if (this->birth_message_.topic.empty() || this->birth_message_.topic != this->last_will_.topic) {
      this->availability_.topic = "";
      return;
    }
    this->availability_.topic = this->birth_message_.topic;
    this->availability_.payload_available = this->birth_message_.payload;
    this->availability_.payload_not_available = this->last_will_.payload;
  }

  MQTTCredentials credentials_{
      .address = "", .port = 1883, .username = "", .password = "", .client_id = "", .clean_session = false};
  MQTTMessage last_will_{};
  MQTTMessage birth_message_{};
  MQTTMessage shutdown_message_{};
  MQTTMessage log_message_{};
  Availability availability_{};
  std::vector<Published> echoes_;
  // Upstream's defaults, before codegen sets them.
  MQTTDiscoveryInfo discovery_info_{
      .prefix = "homeassistant",
      .retain = true,
      .discover_ip = true,
      .clean = false,
      .unique_id_generator = MQTT_LEGACY_UNIQUE_ID_GENERATOR,
      .object_id_generator = MQTT_NONE_OBJECT_ID_GENERATOR,
  };
  std::string topic_prefix_{};
  int log_level_{ESPHOME_LOG_LEVEL};
  uint16_t keep_alive_s_{15};
  uint32_t reboot_timeout_{300000};
  bool enable_on_boot_{true};
  bool enabled_{false};
  bool connected_{false};
  bool dispatching_{false};
  bool removed_while_dispatching_{false};
  uint16_t subscribes_sent_{0};  // on this connection
  uint16_t subacks_received_{0};
  bool publish_nan_as_none_{false};
  bool wait_for_connection_{false};
  size_t discovery_info_calls_{0};
  size_t disable_discovery_calls_{0};
  std::vector<MQTTSubscription> subscriptions_;
  std::vector<MQTTComponent *> children_;
  std::vector<mqtt_on_connect_callback_t> on_connect_;
  std::vector<mqtt_on_disconnect_callback_t> on_disconnect_;
};

}  // namespace esphome::mqtt

// The drivers above that walk the children need MQTTComponent whole.
#include "mqtt_component.h"

#endif  // USE_MQTT
