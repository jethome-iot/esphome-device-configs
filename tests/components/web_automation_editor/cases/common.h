#pragma once
#include <gtest/gtest.h>
#include <ArduinoJson.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "esphome/components/automations/automation_storage.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/climate_hub/climate_hub.h"
#include "esphome/components/dir_storage/dir_storage.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/web_automation_editor/web_automation_editor.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome::web_automation_editor::testing {

// The warnings the process logs. Registered once: the logger keeps its listeners.
inline std::vector<std::string> &warnings() {
  static std::vector<std::string> *lines = [] {
    auto *all = new std::vector<std::string>();
    logger::global_logger->add_log_callback(
        all, [](void *self, uint8_t level, const char *, const char *message, size_t len) {
          if (level == ESPHOME_LOG_LEVEL_WARN)
            static_cast<std::vector<std::string> *>(self)->emplace_back(message, len);
        });
    return all;
  }();
  return *lines;
}

class FakeSwitch : public switch_::Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

// The entities the API may list and the rules may name. Registered once: App keeps the
// pointers for the life of the process.
struct Entities {
  binary_sensor::BinarySensor in1;
  sensor::Sensor temp;
  FakeSwitch relay1;
  FakeSwitch hidden;
  // entity_category: config, as the board's ESPHome OTA switch: no rule may name it.
  FakeSwitch config_switch;
};

// entity_fields for an entity declared with `entity_category: config`.
inline constexpr uint32_t CONFIG_CATEGORY = uint32_t{ENTITY_CATEGORY_CONFIG} << ENTITY_FIELD_ENTITY_CATEGORY_SHIFT;

inline Entities &entities() {
  static Entities *instance = [] {
    auto *e = new Entities();
    App.register_binary_sensor(&e->in1, "In 1", fnv1_hash("in_1"), 0);
    // Units are indices into the table codegen builds from test.yaml, where "°C" is the only one.
    App.register_sensor(&e->temp, "Temp", fnv1_hash("temp"), 1u << ENTITY_FIELD_UOM_SHIFT);
    App.register_switch(&e->relay1, "Relay 1", fnv1_hash("relay_1"), 0);
    App.register_switch(&e->hidden, "Hidden", fnv1_hash("hidden"), 1u << ENTITY_FIELD_INTERNAL_SHIFT);
    App.register_switch(&e->config_switch, "Config Switch", fnv1_hash("config_switch"), CONFIG_CATEGORY);
    return e;
  }();
  return *instance;
}

// An engine a test can empty: the entities keep a callback into every engine that subscribed,
// so engines are never destroyed, only forgotten.
class TestEngine : public automations::AutomationStorage {
 public:
  void forget() {
    this->automations_.clear();
    this->config_storage_.clear();
    this->left_on_flash_.clear();
    this->past_limits_.clear();
    this->undeletable.clear();
    this->heap = nullptr;
  }
  // The internal heap the engine sees, when set; the host's has no end otherwise.
  std::function<automations::HeapRoom()> heap;
  automations::HeapRoom heap_() const override { return this->heap ? this->heap() : AutomationStorage::heap_(); }
  // What a boot short of heap leaves of a file: its name, the file unread.
  void leave_on_flash(const std::string &filename) { this->left_on_flash_.push_back(filename); }
  // What a boot leaves of a file whose rule is past the limits: its name, the file as it was.
  void leave_past_the_limits(const std::string &filename) { this->past_limits_.push_back(filename); }
  // Rule files the flash refuses to unlink, by basename, as a full or failing partition does.
  std::vector<std::string> undeletable;
  // A rule read from its file as a boot reads it, past the checks a save makes: one an older
  // firmware wrote.
  void load_file(const std::string &path) {
    ASSERT_TRUE(this->load_automation_from_file_(path)) << path;
    automations::AutomationConfig *config = this->config_storage_.get_config(this->config_storage_.size() - 1);
    this->automations_.push_back(automations::RuntimeAutomation::build(this, *config, &config->build_error));
  }

  // A host build has one task, so every job runs inline and a handler that read the list where
  // it stands would answer exactly like one that handed the read over. What crossed is counted
  // here instead, and `loop_busy` refuses a job the way the dispatcher does when the loop task
  // never gets to it. What this cannot reach is the crossing itself -- the dispatcher takes its
  // on-loop-task branch here; the handshake is `tests/components/loop_job/`.
  int jobs{0};
  bool loop_busy{false};
  // The clock a run's start is stamped on, moved by the test.
  uint64_t uptime{0};
  // Called with the job's number before it runs: what the loop task did between two jobs.
  std::function<void(int)> before_job;

  bool run_on_loop(std::function<bool()> &&job) override {
    this->jobs++;
    if (this->before_job)
      this->before_job(this->jobs);
    if (this->loop_busy)
      return false;
    return automations::AutomationStorage::run_on_loop(std::move(job));
  }
  uint64_t uptime_ms() const override { return this->uptime; }
  // The startup event setup() defers.
  void startup() { this->startup_(); }

 protected:
  bool remove_file_(const std::string &filepath) override {
    for (const std::string &name : this->undeletable) {
      if (filepath.size() > name.size() &&
          filepath.compare(filepath.size() - name.size() - 1, name.size() + 1, "/" + name) == 0)
        return false;
    }
    return AutomationStorage::remove_file_(filepath);
  }
};

// The hub, its loop jobs counted and refused at will, as TestEngine's are.
class TestHub : public climate_hub::ClimateHub {
 public:
  int jobs{0};
  bool loop_busy{false};

  bool run_on_loop(std::function<bool()> &&job) override {
    this->jobs++;
    if (this->loop_busy)
      return false;
    return climate_hub::ClimateHub::run_on_loop(std::move(job));
  }
};

// The one hub of the process, over a folder of its own: App has room for the one pool
// test.yaml declares. The cases add thermostats and the fixture removes them.
inline TestHub &hub() {
  static TestHub *instance = [] {
    mkdir(".storage", 0755);
    static dir_storage::DirStorage storage;
    storage.set_base_path(".storage/thermostats");
    storage.setup();
    const std::string folder = storage.get_base_path() + "/climates";
    if (DIR *dir = opendir(folder.c_str())) {
      while (struct dirent *entry = readdir(dir)) {
        if (entry->d_name[0] != '.')
          remove((folder + "/" + entry->d_name).c_str());
      }
      closedir(dir);
    }
    auto *h = new TestHub();
    h->set_storage(&storage);
    h->set_max_controllers(2);
    h->setup();
    return h;
  }();
  return *instance;
}

// A stopped thermostat named `name`, with an Eco preset: a rule may name it, and it holds no
// relay the cases switch.
inline std::string add_thermostat(const char *name) {
  climate_hub::ClimateConfig config;
  config.name = name;
  config.enabled = false;
  config.sensor_id = "temp";
  config.heat.relay_id = "relay_1";
  climate_hub::PresetConfig eco;
  eco.name = "Eco";
  eco.setpoint = 18.f;
  config.presets.push_back(eco);
  climate_hub::Result created = hub().create(config);
  EXPECT_TRUE(created.ok) << created.error;
  return created.id;
}

// The editor with the reboot held back: App.safe_reboot() would end the process. `allocator`, when
// set, is what the body and its parse draw on.
class TestEditor : public WebAutomationEditor {
 public:
  using WebAutomationEditor::WebAutomationEditor;
  int reboots{0};
  ArduinoJson::Allocator *allocator{nullptr};

 protected:
  void reboot_() override { this->reboots++; }
  ArduinoJson::Allocator *json_allocator_() const override {
    return this->allocator != nullptr ? this->allocator : WebAutomationEditor::json_allocator_();
  }
};

// One answered request: whether a handler claimed it, and what it said.
struct Reply {
  bool claimed{false};
  int code{0};
  std::string type;
  std::string body;
  JsonDocument json;

  JsonVariant operator[](const char *key) { return this->json[key]; }
  std::string error() { return this->json["error"] | ""; }
  std::string message() { return this->json["message"] | ""; }
};

static const char *const PORCH_LIGHT =
    R"({"name":"Porch light","enabled":true,"mode":"single","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
static const char *const FAN =
    R"({"name":"Fan \"on\" when hot","enabled":false,"mode":"restart","triggers":[{"source":"temperature","type":"above","object_id":"temp","threshold":28}],"condition":{"type":"input","object_id":"in_1","state":"true"},"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"},{"source":"delay","delay_ms":5000}],"else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})";

// The editor over a real engine over a temporary directory, reached through the harness's
// web_server_base stand-in exactly as a request from the network would reach it.
class Editor : public ::testing::Test {
 protected:
  void SetUp() override {
    // web_origin_guard serves a Host only when it names this device, as device.local does (#107).
    static const bool named = (App.pre_setup("device", 6, "", 0), true);
    (void) named;
    entities();
    hub();
    hub().jobs = 0;
    mkdir(".storage", 0755);
    char folder[] = ".storage/XXXXXX";
    ASSERT_NE(mkdtemp(folder), nullptr);
    this->backend.set_base_path(folder);
    this->backend.setup();
    this->engine = &this->new_engine();
    this->engine->set_storage(&this->backend);
    this->engine->setup();
    ASSERT_FALSE(this->engine->is_failed());
    // The device has booted: a request arrives long after the startup event.
    this->engine->startup();
    this->editor = std::make_unique<TestEditor>(&this->base, this->engine);
    this->editor->setup();
  }

  void TearDown() override {
    chmod(this->rules().c_str(), 0755);
    this->engine->forget();
    hub().loop_busy = false;
    std::vector<std::string> ids;
    for (const auto &config : hub().store().all())
      ids.push_back(config->id);
    for (const std::string &id : ids)
      hub().remove(id);
    for (const std::string &name : this->files())
      remove((this->rules() + "/" + name).c_str());
    rmdir(this->rules().c_str());
    rmdir(this->backend.get_base_path().c_str());
  }

  TestEngine &new_engine() {
    static std::vector<std::unique_ptr<TestEngine>> all;
    all.push_back(std::make_unique<TestEngine>());
    return *all.back();
  }

  std::string rules() const { return this->backend.get_base_path() + "/automations"; }

  std::vector<std::string> files() const {
    std::vector<std::string> names;
    DIR *dir = opendir(this->rules().c_str());
    if (dir == nullptr)
      return names;
    while (struct dirent *entry = readdir(dir)) {
      if (entry->d_name[0] != '.')
        names.emplace_back(entry->d_name);
    }
    closedir(dir);
    return names;
  }

  // @p origin is what a page on another site would carry; nullptr is a client that sends none.
  Reply call(http_method method, const std::string &route, const std::string &body = "",
             const std::string &content_type = "application/json", const char *origin = nullptr) {
    AsyncWebServerRequest request(method, "/automation-editor/api/" + route, body, content_type);
    request.set_header("Host", HOST);
    if (origin != nullptr)
      request.set_header("Origin", origin);
    Reply reply;
    reply.claimed = this->base.get_server()->dispatch(request);
    reply.code = request.response_code;
    reply.type = request.response_type;
    reply.body = request.response_body;
    EXPECT_LE(request.responses, 1) << route << " was answered twice";
    if (!reply.body.empty() && reply.type == "application/json")
      EXPECT_EQ(deserializeJson(reply.json, reply.body), DeserializationError::Ok) << reply.body;
    return reply;
  }
  Reply get(const std::string &route) { return this->call(HTTP_GET, route); }
  Reply post(const std::string &route, const std::string &body = "") { return this->call(HTTP_POST, route, body); }

  // Creates a rule and returns its id, 0 when the API refused it.
  uint32_t create(const char *json) {
    Reply reply = this->post("save", json);
    EXPECT_EQ(reply.code, 200) << reply.body;
    return reply["id"] | 0;
  }

  // The Host every case is addressed to; a page on another site says so by carrying an Origin
  // that is not this.
  static constexpr const char *HOST = "device.local";

  dir_storage::DirStorage backend;
  TestEngine *engine{nullptr};
  web_server_base::WebServerBase base;
  std::unique_ptr<TestEditor> editor;
};

}  // namespace esphome::web_automation_editor::testing
