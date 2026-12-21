#pragma once
#include <gtest/gtest.h>
#include <ArduinoJson.h>
#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "esphome/components/automations/automation_config.h"
#include "esphome/components/automations/automation_storage.h"
#include "esphome/components/automations/runtime_automation.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/host/preferences.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome::automations::testing {

// A mounted directory, the way littlefs_storage presents the partition.
class FakeStorage : public filesystem_storage_abstract::FilesystemStorageAbstract {
 public:
  std::string path;
  bool mounted{true};
  bool is_mounted() const override { return this->mounted; }
  const std::string &get_base_path() const override { return this->path; }
  const char *get_filesystem_type() const override { return "Directory"; }
  // Never called here: a factory reset is the dashboard's and the menu's business.
  bool request_format() override { return false; }
};

// What the process logs: the errors and warnings, and every line. Registered once: the logger
// keeps its listeners, and has room for one.
class LogCapture {
 public:
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
  std::vector<std::string> lines;

  static LogCapture &instance() {
    static LogCapture *capture = [] {
      auto *c = new LogCapture();
      logger::global_logger->add_log_callback(c, &LogCapture::on_log);
      return c;
    }();
    return *capture;
  }
  void clear() {
    this->errors.clear();
    this->warnings.clear();
    this->lines.clear();
  }
  bool has(const std::vector<std::string> &lines, const char *needle) const { return count(lines, needle) > 0; }
  size_t count(const std::vector<std::string> &lines, const char *needle) const {
    return std::count_if(lines.begin(), lines.end(),
                         [needle](const std::string &line) { return line.find(needle) != std::string::npos; });
  }

 protected:
  static void on_log(void *self, uint8_t level, const char *, const char *message, size_t len) {
    auto *capture = static_cast<LogCapture *>(self);
    capture->lines.emplace_back(message, len);
    if (level == ESPHOME_LOG_LEVEL_ERROR) {
      capture->errors.emplace_back(message, len);
    } else if (level == ESPHOME_LOG_LEVEL_WARN) {
      capture->warnings.emplace_back(message, len);
    }
  }
};

// Remembers every write; the state follows it like an optimistic template switch. on_change
// runs when the state actually changes, where a YAML on_turn_on would.
class FakeSwitch : public switch_::Switch {
 public:
  int writes{0};
  std::function<void()> on_change;

 protected:
  void write_state(bool state) override {
    const bool changed = state != this->state;
    this->writes++;
    this->publish_state(state);
    if (changed && this->on_change)
      this->on_change();
  }
};

// Only has to exist: the engine asks has_rtc() before it builds a cron trigger.
class FakeClock : public time::RealTimeClock {
 public:
  void update() override {}
};

// The generated setup would have installed the host backend before anything asked for a
// preference; main.cpp never runs it. The directory goes next to the binary, not into $HOME.
inline void install_preferences() {
  [[maybe_unused]] static const bool ONCE = [] {
    setenv("ESPHOME_PREFDIR", ".prefs", 0);
    host::setup_preferences();
    return true;
  }();
}

// Holds the delays instead of handing them to the scheduler, so a test fires them itself, and
// takes its clocks from the test: `ms` for click timing, `uptime` for when a run started, `now`
// (epoch seconds, 0 = not set) and `offset` (seconds the local clock is ahead of UTC) for cron.
class FakeEngine : public AutomationStorage {
 public:
  struct Delay {
    uint32_t id;
    uint32_t ms;
    std::function<void()> f;
  };
  std::vector<Delay> delays;
  uint32_t ms{0};
  uint64_t uptime{0};
  time_t now{0};
  int32_t offset{0};

  uint32_t now_ms() const override { return this->ms; }
  uint64_t uptime_ms() const override { return this->uptime; }
  // The internal heap the engine sees, when set; the host's has no end otherwise. Called for each
  // check, so a test can make it shrink as rules load.
  std::function<HeapRoom()> heap;
  HeapRoom heap_() const override { return this->heap ? this->heap() : AutomationStorage::heap_(); }
  // What the documents a rule's file is read, measured and written from draw on, when set.
  ArduinoJson::Allocator *doc_allocator = nullptr;
  ArduinoJson::Allocator *json_allocator_() const override {
    return this->doc_allocator != nullptr ? this->doc_allocator : AutomationStorage::json_allocator_();
  }
  // One cron tick, as the engine's one-second interval would run it.
  void tick() { this->check_time_(); }
  // The startup event setup() defers.
  void startup() { this->startup_(); }
  // A rule that runs inside this engine without going through the storage.
  void adopt(std::unique_ptr<RuntimeAutomation> rule) { this->automations_.push_back(std::move(rule)); }
  RuntimeAutomation *rule(size_t index) {
    return index < this->automations_.size() ? this->automations_[index].get() : nullptr;
  }
  // Drops the rules without touching the files, for an engine a test is done with.
  void forget() {
    this->automations_.clear();
    this->config_storage_.clear();
    this->heap = nullptr;
  }

  void schedule_delay(uint32_t id, uint32_t delay_ms, std::function<void()> &&f) override {
    this->delays.push_back({id, delay_ms, std::move(f)});
  }
  void cancel_delay(uint32_t id) override {
    for (auto it = this->delays.begin(); it != this->delays.end(); ++it) {
      if (it->id == id) {
        this->delays.erase(it);
        return;
      }
    }
  }
  // Runs the oldest pending delay. False when there is none.
  bool fire_next() {
    if (this->delays.empty())
      return false;
    Delay d = std::move(this->delays.front());
    this->delays.erase(this->delays.begin());
    d.f();
    return true;
  }
  // The clock, on a flash with nothing stored. sync() first: it runs the backend's lazy read of
  // the file, and a reset before that would be undone by the next call that triggers it.
  void with_clock() {
    install_preferences();
    global_preferences->sync();
    global_preferences->reset();
    global_preferences->sync();
    this->set_time_source(&this->clock_);
    this->restore_hold_();
  }
  // A restart: what the engine kept in RAM is gone, what it stored is read back.
  void restart() {
    this->last_check_.reset();
    this->held_until_.reset();
    this->restore_hold_();
  }

  // Rule files this engine's filesystem refuses to unlink, by basename: a full or failing
  // flash does that, and no host filesystem can be made to refuse one file.
  std::vector<std::string> undeletable;

 protected:
  bool remove_file_(const std::string &filepath) override {
    for (const std::string &name : this->undeletable) {
      if (filepath.size() > name.size() &&
          filepath.compare(filepath.size() - name.size() - 1, name.size() + 1, "/" + name) == 0)
        return false;
    }
    return AutomationStorage::remove_file_(filepath);
  }

  ESPTime clock_now_() override {
    if (this->now == 0)
      return ESPTime{};
    ESPTime time = ESPTime::from_epoch_utc(this->now + this->offset);
    time.timestamp = this->now;
    return time;
  }
  FakeClock clock_;
};

// entity_fields for an entity declared with `entity_category: config`.
inline constexpr uint32_t CONFIG_CATEGORY = uint32_t{ENTITY_CATEGORY_CONFIG} << ENTITY_FIELD_ENTITY_CATEGORY_SHIFT;

// The entities the rules under test may name. Registered once: App keeps the pointers for the
// life of the process and the engine finds them by the hash of their object id. `room` and
// `boiler` are what the thermostats run on.
struct Entities {
  binary_sensor::BinarySensor in1;
  binary_sensor::BinarySensor in2;
  sensor::Sensor temp;
  sensor::Sensor room;
  FakeSwitch relay1;
  FakeSwitch relay2;
  FakeSwitch boiler;
  // entity_category: config, as the board's ESPHome OTA switch: no rule may name it.
  FakeSwitch config_switch;
};

// The entity field that gives `unit`, from the table codegen built out of test.yaml's units.
inline uint32_t unit_field(const char *unit) {
  for (uint32_t index = 1; index <= 0xFF; index++) {
    const char *known = entity_uom_lookup(static_cast<uint8_t>(index));
    if (*known == '\0')
      break;
    if (strcmp(known, unit) == 0)
      return index << ENTITY_FIELD_UOM_SHIFT;
  }
  return 0;
}

inline Entities &entities() {
  static Entities *instance = [] {
    auto *e = new Entities();
    App.register_binary_sensor(&e->in1, "In 1", fnv1_hash("in_1"), 0);
    App.register_binary_sensor(&e->in2, "In 2", fnv1_hash("in_2"), 0);
    App.register_sensor(&e->temp, "Temp", fnv1_hash("temp"), 0);
    App.register_sensor(&e->room, "Room", fnv1_hash("room"), unit_field("°C"));
    App.register_switch(&e->relay1, "Relay 1", fnv1_hash("relay_1"), 0);
    App.register_switch(&e->relay2, "Relay 2", fnv1_hash("relay_2"), 0);
    App.register_switch(&e->boiler, "Boiler", fnv1_hash("boiler"), 0);
    App.register_switch(&e->config_switch, "Config Switch", fnv1_hash("config_switch"), CONFIG_CATEGORY);
    return e;
  }();
  return *instance;
}

// Back to the state a fresh boot would have, as far as a test can tell.
inline void reset_entities() {
  Entities &e = entities();
  e.in1.set_trigger_on_initial_state(true);
  e.in1.publish_state(false);
  e.in2.publish_state(false);
  e.temp.state = NAN;
  for (FakeSwitch *sw : {&e.relay1, &e.relay2, &e.boiler, &e.config_switch}) {
    sw->on_change = nullptr;
    sw->publish_state(false);
    sw->writes = 0;
  }
}

template<typename T> bool load(const char *json, T &out) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    ADD_FAILURE() << "test JSON does not parse: " << json;
    return false;
  }
  JsonObject obj = doc.as<JsonObject>();
  return out.deserialize(obj);
}

template<typename T> std::string dump(const T &config) {
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  config.serialize(obj);
  std::string text;
  serializeJson(doc, text);
  return text;
}

inline std::unique_ptr<RuntimeAutomation> build_rule(FakeEngine &engine, const char *json) {
  AutomationConfig config;
  if (!load(json, config))
    return nullptr;
  return RuntimeAutomation::build(&engine, config);
}

}  // namespace esphome::automations::testing
