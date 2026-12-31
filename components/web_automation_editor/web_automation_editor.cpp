#include "web_automation_editor.h"
#include <ArduinoJson.h>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>
#include "esphome/components/automations/entity_lookup.h"
#include "esphome/components/automations/enums.h"
#include "esphome/components/automations/quoted.h"
#include "esphome/components/chunk_writer/chunk_writer.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#ifdef USE_CLIMATE_HUB
#include "esphome/components/climate_hub/climate_hub.h"
#endif
#ifdef USE_PSRAM
#include "esphome/components/json/json_util.h"
#endif

namespace esphome::web_automation_editor {

static const char *const TAG = "web_automation_editor";
// The same ceiling the engine puts on a rule file.
static const size_t MAX_BODY_BYTES = 16384;
static const char *const LOW_MEMORY = R"({"success":false,"error":"Device is low on memory; try again"})";
// The thermostats' and the schedules' words for the same outcome.
static const char *const DELETED = "Automation deleted";
static const char *const DELETED_NOT_PERSISTED =
    "Automation deleted; its file could not be removed, so it comes back at the next boot";
static const char *const UPDATED = "Automation updated";
static const char *const UPDATED_NOT_PERSISTED =
    "Automation updated; its old file could not be removed, so it comes back under its old name at the next boot";
// How much of a list or an export one loop job serializes before the server sends it: a few rules
// at a time, so a job is short and the document holding them small, whatever the rules and their
// names add up to.
static const size_t BATCH_BYTES = 4096;

// clang-format off
static const Route ROUTES[] = {
    {"list", RouteId::LIST, false},
    {"get", RouteId::GET, false},
    {"save", RouteId::SAVE, true},
    {"delete", RouteId::DELETE, true},
    {"run", RouteId::RUN, true},
    {"export", RouteId::EXPORT, false},
    {"entities", RouteId::ENTITIES, false},
    {"schema", RouteId::SCHEMA, false},
    {"reboot", RouteId::REBOOT, true},
    {"ping", RouteId::PING, false},
};
// clang-format on

// What the editor may offer; the engine's parsers are the authority on each word. Climate only
// with the hub: without it a climate action never builds, so it cannot be saved.
static_assert(automations::NAME_MAX_LENGTH == 48, "the schema below names the limit");
static const char *const SCHEMA = R"({
  "triggers": [
    {"type": "input", "subtypes": ["press", "release", "click", "state_change"]},
    {"type": "temperature", "subtypes": ["above", "below", "range"]},
    {"type": "cron", "subtypes": []},
    {"type": "startup", "subtypes": []},
    {"type": "switch", "subtypes": ["turn_on", "turn_off", "state_change"]},
    {"type": "condition", "subtypes": []}
  ],
  "conditions": [
    {"type": "input"},
    {"type": "switch"},
    {"type": "temperature", "subtypes": ["above", "below", "range"]},
    {"type": "and"},
    {"type": "or"},
    {"type": "xor"}
  ],
  "actions": [
    {"type": "switch", "subtypes": ["turn_on", "turn_off", "toggle", "follow"]},
    {"type": "delay"})"
#ifdef USE_CLIMATE_HUB
                                  R"(,
    {"type": "climate", "subtypes": ["turn_on", "turn_off", "set_preset", "set_target", "follow"]})"
#endif
                                  R"(
  ],
  "cron_presets": ["daily", "hourly", "every_n_minutes", "weekly", "monthly", "custom"],
  "name_max_length": 48
})";

// web_server_idf knows a handful of codes and turns every other one into a 500; send_error_
// sends these, and httpd keeps the pointer, hence literals.
static const char *status_line(int code) {
  switch (code) {
    case 400:
      return "400 Bad Request";
    case 404:
      return "404 Not Found";
    case 409:
      return "409 Conflict";
    case 507:
      return "507 Insufficient Storage";
    default:
      return "500 Internal Server Error";
  }
}

void WebAutomationEditor::setup() {
  this->base_->init();
  this->base_->add_handler(&this->guard_);
}

void WebAutomationEditor::dump_config() {
  ESP_LOGCONFIG(TAG, "Web Automation Editor:");
  ESP_LOGCONFIG(TAG, "  API: %s/api/", this->url_prefix_.c_str());
}

std::string WebAutomationEditor::url_(AsyncWebServerRequest *request) const {
#ifdef USE_ESP32
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  return std::string(request->url_to(buf));
#else
  return request->url();
#endif
}

// The route @p url names, or nullptr. The name is the whole tail: "list/" is not a list.
const Route *WebAutomationEditor::route_for_(const std::string &url) const {
  const std::string api = this->url_prefix_ + "/api/";
  if (!url.starts_with(api))
    return nullptr;
  const std::string tail = url.substr(api.size());
  for (const Route &route : ROUTES) {
    if (tail == route.name)
      return &route;
  }
  return nullptr;
}

bool WebAutomationEditor::canHandle(AsyncWebServerRequest *request) const {
  return this->route_for_(this->url_(request)) != nullptr;
}

void WebAutomationEditor::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                     size_t total) {
  if (index == 0) {
    this->reset_body_();
    this->body_total_ = total;
    this->body_too_large_ = total > MAX_BODY_BYTES;
    // All of it at once, or none: a string grown chunk by chunk needs a block up to twice the body
    // while the old one is still held, and aborts where the heap has none.
    if (!this->body_too_large_ && total > 0) {
      this->body_ = static_cast<char *>(this->json_allocator_()->allocate(total));
      this->body_no_memory_ = this->body_ == nullptr;
    }
  }
  if (this->body_ != nullptr && this->body_received_ + len <= this->body_total_)
    memcpy(this->body_ + this->body_received_, data, len);
  this->body_received_ += len;
}

void WebAutomationEditor::handleRequest(AsyncWebServerRequest *request) {
  const std::string url = this->url_(request);
  const Route *route = this->route_for_(url);
  // Verbose, not debug: the editor polls the rule list and entities every few seconds.
  ESP_LOGV(TAG, "Handling request: %s", url.c_str());
  // The buffer is this request's only if it is complete and sized for it.
  if (this->body_total_ != request->contentLength() || this->body_received_ != this->body_total_)
    this->reset_body_();
  if (route != nullptr && this->check_method_(request, *route)) {
    switch (route->id) {
      case RouteId::LIST:
        this->handle_list_(request);
        break;
      case RouteId::GET:
        this->handle_get_(request);
        break;
      case RouteId::SAVE:
        this->handle_save_(request);
        break;
      case RouteId::DELETE:
        this->handle_delete_(request);
        break;
      case RouteId::RUN:
        this->handle_run_(request);
        break;
      case RouteId::EXPORT:
        this->handle_export_(request);
        break;
      case RouteId::ENTITIES:
        this->handle_entities_(request);
        break;
      case RouteId::SCHEMA:
        this->handle_schema_(request);
        break;
      case RouteId::REBOOT:
        this->send_success_(request, "Rebooting device...");
        this->reboot_();
        break;
      case RouteId::PING:
        request->send(200, "application/json", R"({"status":"ok"})");
        break;
    }
  }
  this->reset_body_();
}

// Releases the buffer rather than keep a request's worth of heap between calls.
void WebAutomationEditor::reset_body_() {
  if (this->body_ != nullptr)
    this->json_allocator_()->deallocate(this->body_);
  this->body_ = nullptr;
  this->body_total_ = 0;
  this->body_received_ = 0;
  this->body_too_large_ = false;
  this->body_no_memory_ = false;
}

// The whole parameter, decimal, non-zero, within uint32_t: "1junk" is not rule 1.
bool WebAutomationEditor::read_id_(AsyncWebServerRequest *request, uint32_t &id) {
  if (!request->hasParam("id")) {
    this->send_error_(request, "Missing id parameter");
    return false;
  }
  const std::string &value = request->getParam("id")->value();
  uint64_t parsed = 0;
  bool valid = !value.empty() && value.size() <= 10;
  for (size_t i = 0; valid && i < value.size(); i++) {
    valid = value[i] >= '0' && value[i] <= '9';
    parsed = parsed * 10 + (value[i] - '0');
  }
  if (!valid || parsed == 0 || parsed > UINT32_MAX) {
    this->send_error_(request, "Invalid id parameter");
    return false;
  }
  id = static_cast<uint32_t>(parsed);
  return true;
}

bool WebAutomationEditor::check_method_(AsyncWebServerRequest *request, const Route &route) {
  if (request->method() == (route.mutating ? HTTP_POST : HTTP_GET))
    return true;
  const char *allow = route.mutating ? "POST" : "GET";
  ESP_LOGW(TAG, "Refusing %s on a %s-only route", route.name, allow);
  this->send_status_(request, "405 Method Not Allowed", allow, R"({"success":false,"error":"Method not allowed"})");
  return false;
}

void WebAutomationEditor::handle_list_(AsyncWebServerRequest *request) {
  this->send_rules_(request, R"({"automations":[)",
                    [this](const automations::AutomationConfig &config, JsonArray rows) {
                      JsonObject row = rows.add<JsonObject>();
                      row["id"] = config.id;
                      row["name"] = config.name;
                      row["enabled"] = config.enabled;
                      row["trigger_count"] = config.triggers.size();
                      row["action_count"] = config.actions.size();
                      row["else_action_count"] = config.else_actions.size();
                      row["mode"] = automations::EnumUtils::automation_mode_to_string(config.mode);
                      row["built"] = config.build_error.empty();
                      row["build_error"] = config.build_error;
                      row["running"] = this->storage_->is_running(config.id);
                      if (config.last_run_ms.has_value()) {
                        // A stamp ahead of the clock reads as just now. Seconds in 32 bits last 136 years, and
                        // ArduinoJson may not carry 64-bit integers.
                        const uint64_t now = this->storage_->uptime_ms();
                        const uint64_t since = now > *config.last_run_ms ? now - *config.last_run_ms : 0;
                        row["last_run_s"] = static_cast<uint32_t>(since / 1000);
                      } else {
                        row["last_run_s"] = nullptr;
                      }
                    });
}

// On the loop task, where the rule list lives: find_ and the handlers' reads of it run inside
// a job, never here.
const automations::AutomationConfig *WebAutomationEditor::find_(uint32_t id) const {
  for (const auto &config : this->storage_->configs().get_all_configs()) {
    if (config.id == id)
      return &config;
  }
  return nullptr;
}

void WebAutomationEditor::handle_get_(AsyncWebServerRequest *request) {
  uint32_t id;
  if (!this->read_id_(request, id))
    return;
  JsonDocument doc;
  bool missing = false;
  const bool read = this->storage_->run_on_loop([&]() {
    const automations::AutomationConfig *config = this->find_(id);
    if (config == nullptr) {
      missing = true;
      return false;
    }
    JsonObject obj = doc.to<JsonObject>();
    config->serialize(obj);
    return true;
  });
  if (!read) {
    if (missing) {
      this->send_error_(request, "Automation not found", 404);
    } else {
      this->send_busy_(request);
    }
    return;
  }
  this->send_doc_(request, doc);
}

void WebAutomationEditor::handle_save_(AsyncWebServerRequest *request) {
  if (this->body_too_large_) {
    this->send_status_(request, "413 Payload Too Large", nullptr,
                       R"({"success":false,"error":"Request body over 16 KiB"})");
    return;
  }
  if (this->body_no_memory_) {
    ESP_LOGW(TAG, "No room for a %u-byte body", static_cast<unsigned>(this->body_total_));
    this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
    return;
  }
  if (this->body_ == nullptr) {
    this->send_error_(request, "Empty request body");
    return;
  }
  automations::AutomationConfig config;
  {
    JsonDocument doc(this->json_allocator_());
    const DeserializationError error =
        deserializeJson(doc, static_cast<const char *>(this->body_), this->body_received_);
    // Parsed: the body and then the document give their room back before the rule is checked and
    // written, which holds it once more as its file.
    this->reset_body_();
    if (error == DeserializationError::NoMemory) {
      this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
      return;
    }
    if (error) {
      this->send_error_(request, std::string("JSON parse error: ") + error.c_str());
      return;
    }
    // A name past the limit is refused before the config copies it onto the internal heap, where a
    // long one was a block of its length held a few times over through the save.
    const JsonString name = doc["name"].as<JsonString>();
    std::string too_long;
    if (!automations::AutomationStorage::name_fits(std::string_view(name.c_str(), name.size()), &too_long)) {
      this->send_error_(request, too_long);
      return;
    }
    // The lists are counted on the document first: a rule past the limits builds nothing, and one
    // within them builds its lists only where a block holds them all.
    const automations::RuleCounts counts = automations::RuleCounts::of(doc.as<JsonObjectConst>());
    std::string past_limit;
    if (!counts.within_limits(&past_limit)) {
      this->send_error_(request, past_limit);
      return;
    }
    if (!this->storage_->has_block_to_parse(counts)) {
      this->send_error_(request, automations::NO_MEMORY_TO_SAVE, 507);
      return;
    }
    // A string past its key's longest is refused before it is copied, with the reason.
    std::string refused;
    if (!config.deserialize(doc.as<JsonObject>(), &refused)) {
      this->send_error_(request, refused.empty() ? "Failed to parse automation config" : refused);
      return;
    }
  }
  const uint32_t id = config.id;
  // The checks and the write go over to the loop task together: split, the answer would
  // describe a list that had already moved on. The mutators marshal themselves, and run
  // straight through from in here.
  std::string reason;
  int code = 400;
  uint32_t assigned = 0;
  bool persisted = false;
  // Why the engine could not build it, when that was the refusal: what it names is missing.
  std::string missing;
  const bool wrote = this->storage_->run_on_loop([&]() {
    const automations::AutomationConfig *stored = nullptr;
    if (id > 0) {
      stored = this->find_(id);
      if (stored == nullptr) {
        code = 404;
        reason = "Automation not found";
        return false;
      }
    } else {
      // The engine's own refusals in its order, here before the room to store the rule is weighed:
      // more room would let the rule past neither. The memory to read it was weighed above.
      if (this->storage_->at_rule_limit()) {
        code = 507;
        reason = automations::TOO_MANY_RULES;
        return false;
      }
      reason = this->storage_->files_wait_reason();
      if (!reason.empty()) {
        code = 507;
        return false;
      }
    }
    // Before the names are compared, which copies the name twice.
    if (!this->storage_->has_room_to_save(config, stored)) {
      code = 507;
      reason = automations::NO_MEMORY_TO_SAVE;
      return false;
    }
    // The engine refuses a taken name too; this is here to answer with the reason.
    // Whole: the check on the body held it to the name limit.
    if (this->storage_->is_name_taken(config.name, config.id)) {
      reason = "An automation named \"" + config.name + "\" already exists";
      return false;
    }
    if (id > 0) {
      if (!this->storage_->update_automation(id, std::move(config), &missing, &persisted)) {
        reason = missing.empty() ? "Failed to update automation" : missing;
        // A rename while files wait on flash is refused as an add is.
        if (missing == automations::NO_MEMORY_TO_SAVE || missing.ends_with(automations::FILES_WAIT_REASON_END))
          code = 507;
        if (missing == automations::NOT_WRITTEN)
          code = 500;
        return false;
      }
      return true;
    }
    assigned = this->storage_->add_automation(std::move(config), &missing);
    if (assigned == 0) {
      reason = missing.empty() ? "Failed to create automation" : missing;
      if (missing == automations::NO_MEMORY_TO_SAVE || missing == automations::TOO_MANY_RULES)
        code = 507;
      if (missing == automations::NOT_WRITTEN)
        code = 500;
      return false;
    }
    return true;
  });

  if (!wrote) {
    // An empty reason means the loop task never took the job: nothing was changed.
    if (reason.empty()) {
      this->send_busy_(request);
    } else {
      this->send_error_(request, reason, code);
    }
    return;
  }
  if (id > 0) {
    // A rename's old file left whole, as a delete reports it.
    this->send_success_(request, persisted ? UPDATED : UPDATED_NOT_PERSISTED, 0, &persisted);
    return;
  }
  this->send_success_(request, "Automation created", assigned);
}

void WebAutomationEditor::handle_delete_(AsyncWebServerRequest *request) {
  uint32_t id;
  if (!this->read_id_(request, id))
    return;
  std::string reason;
  int code = 400;
  bool persisted = false;
  const bool removed = this->storage_->run_on_loop([&]() {
    if (this->find_(id) == nullptr) {
      code = 404;
      reason = "Automation not found";
      return false;
    }
    if (!this->storage_->remove_automation(id, &persisted)) {
      reason = "Failed to delete automation";
      return false;
    }
    return true;
  });
  if (!removed) {
    if (reason.empty()) {
      this->send_busy_(request);
    } else {
      this->send_error_(request, reason, code);
    }
    return;
  }
  // The engine blanks a file it cannot unlink; this is the rarer case where that failed too.
  // `persisted` as set_enable_automation reports it, so a client need not parse the message for it.
  this->send_success_(request, persisted ? DELETED : DELETED_NOT_PERSISTED, 0, &persisted);
}

void WebAutomationEditor::handle_run_(AsyncWebServerRequest *request) {
  uint32_t id;
  if (!this->read_id_(request, id))
    return;
  std::string reason;
  int code = 409;
  const bool started = this->storage_->run_on_loop([&]() {
    const automations::AutomationConfig *config = this->find_(id);
    if (config == nullptr) {
      code = 404;
      reason = "Automation not found";
      return false;
    }
    // The rule list holds still while the run plays: an edit from inside it is refused.
    switch (this->storage_->run_automation(id)) {
      case automations::RunResult::STARTED:
        return true;
      case automations::RunResult::NOT_BUILT:
        reason = "Automation cannot run: " + config->build_error;
        return false;
      case automations::RunResult::ALREADY_RUNNING:
        reason = config->mode == automations::AutomationMode::PARALLEL
                     ? "Automation is already running " + std::to_string(automations::MAX_RUNS) + " copies"
                     : "Automation is already running";
        return false;
      default:
        code = 400;
        reason = "Failed to run automation";
        return false;
    }
  });
  if (!started) {
    if (reason.empty()) {
      this->send_busy_(request);
    } else {
      this->send_error_(request, reason, code);
    }
    return;
  }
  this->send_success_(request, "Automation started");
}

// Every rule in its stored form, as the list's rows are sent.
// The files the boot left on flash are named after them: a backup without their rules says so.
void WebAutomationEditor::handle_export_(AsyncWebServerRequest *request) {
  this->send_rules_(request, R"({"version":1,"automations":[)",
                    [](const automations::AutomationConfig &config, JsonArray rules) {
                      JsonObject rule = rules.add<JsonObject>();
                      config.serialize(rule);
                    });
}

// `head`, then what `add` makes of each rule, then the files the boot left on flash and the closing
// brackets, a few rules at a time: each loop job serializes rules into a small document until it
// holds BATCH_BYTES of text, and the server sends that before asking for more. Neither the answer
// nor all the rules in one document need room at once. The rule ids are taken first, so a rule
// deleted meanwhile is left out rather than the walk losing its place. Once the first chunk is out
// the status is sent: a job the loop does not take, or a batch the heap cannot hold, ends the
// answer short, which no client reads as JSON.
void WebAutomationEditor::send_rules_(
    AsyncWebServerRequest *request, const char *head,
    const std::function<void(const automations::AutomationConfig &, JsonArray)> &add) {
  std::vector<uint32_t> ids;
  std::vector<std::string> left;
  const bool listed = this->storage_->run_on_loop([&]() {
    const auto &configs = this->storage_->configs().get_all_configs();
    ids.reserve(configs.size());
    for (const auto &config : configs)
      ids.push_back(config.id);
    left = this->storage_->not_loaded();
    return true;
  });
  if (!listed) {
    this->send_busy_(request);
    return;
  }
  chunk_writer::ChunkWriter writer(request, this->out_, sizeof(this->out_));
  writer.write(head);
  bool first = true;
  JsonDocument doc;
  for (size_t next = 0; next < ids.size();) {
    doc.clear();
    JsonArray batch = doc.to<JsonArray>();
    const bool read = this->storage_->run_on_loop([&]() {
      while (next < ids.size()) {
        const automations::AutomationConfig *config = this->find_(ids[next++]);
        if (config == nullptr)
          continue;
        add(*config, batch);
        if (measureJson(doc) >= BATCH_BYTES)
          break;
      }
      return true;
    });
    if (!read || doc.overflowed()) {
      ESP_LOGW(TAG, "Answer cut short: %s", read ? "a batch did not fit the heap" : "the loop task was busy");
      writer.finish();
      return;
    }
    for (JsonVariant item : batch) {
      if (!first)
        writer.write(",");
      first = false;
      serializeJson(item, writer);
    }
  }
  writer.write("]");
  // Names a person wrote over the file API: escaped as any other string.
  writer.write(R"(,"not_loaded":[)");
  JsonDocument name;
  for (size_t i = 0; i < left.size(); i++) {
    // A copy the heap cannot hold would read as null among the names.
    if (!name.set(left[i])) {
      ESP_LOGW(TAG, "Answer cut short: a file name did not fit the heap");
      writer.finish();
      return;
    }
    if (i > 0)
      writer.write(",");
    serializeJson(name, writer);
  }
  writer.write("]");
  writer.write("}");
  writer.finish();
}

void WebAutomationEditor::handle_entities_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  JsonArray binary_sensors = doc["binary_sensors"].to<JsonArray>();
  JsonArray sensors = doc["sensors"].to<JsonArray>();
  JsonArray switches = doc["switches"].to<JsonArray>();
  JsonArray climates = doc["climates"].to<JsonArray>();
#ifdef USE_CLIMATE_HUB
  // The thermostats are the hub's, on the loop task: read them there, as the rules are.
  climate_hub::ClimateHub *hub = global_climate_hub;
  if (hub != nullptr && !hub->run_on_loop([&]() {
        for (const auto &config : hub->store().all()) {
          JsonObject row = climates.add<JsonObject>();
          row["id"] = config->id;
          row["name"] = config->name;
          JsonArray presets = row["presets"].to<JsonArray>();
          for (const climate_hub::PresetConfig &preset : config->presets) {
            JsonObject entry = presets.add<JsonObject>();
            entry["key"] = preset.key;
            entry["name"] = preset.name;
          }
        }
        return true;
      })) {
    this->send_busy_(request);
    return;
  }
#else
  (void) climates;
#endif
#ifdef USE_BINARY_SENSOR
  for (auto *entity : App.get_binary_sensors()) {
    if (entity->is_internal())
      continue;
    JsonObject row = binary_sensors.add<JsonObject>();
    row["object_id"] = automations::object_id_of(*entity);
    row["name"] = entity->get_name_progmem().ram_ref().c_str();
  }
#endif
#ifdef USE_SENSOR
  for (auto *entity : App.get_sensors()) {
    if (entity->is_internal())
      continue;
    JsonObject row = sensors.add<JsonObject>();
    row["object_id"] = automations::object_id_of(*entity);
    row["name"] = entity->get_name_progmem().ram_ref().c_str();
    row["unit"] = entity->get_unit_of_measurement_ref().c_str();
  }
#endif
#ifdef USE_SWITCH
  for (auto *entity : App.get_switches()) {
    if (!automations::is_output_switch(*entity))
      continue;
    JsonObject row = switches.add<JsonObject>();
    row["object_id"] = automations::object_id_of(*entity);
    row["name"] = entity->get_name_progmem().ram_ref().c_str();
  }
#endif
  std::string json;
  serializeJson(doc, json);
  request->send(200, "application/json", json.c_str());
}

void WebAutomationEditor::handle_schema_(AsyncWebServerRequest *request) {
  request->send(200, "application/json", SCHEMA);
}

void WebAutomationEditor::send_error_(AsyncWebServerRequest *request, const std::string &message, int code) {
  // The refusals memory running short brings answer without the heap: their texts are a count and
  // literals, with nothing to escape.
  if (message == automations::NOT_WRITTEN || message == automations::NO_MEMORY_TO_SAVE ||
      message.ends_with(automations::FILES_WAIT_REASON_END)) {
    char body[256];
    snprintf(body, sizeof(body), R"({"success":false,"error":"%s"})", message.c_str());
    chunk_writer::ChunkWriter writer(request, this->out_, sizeof(this->out_), status_line(code));
    writer.write(body);
    writer.finish();
    return;
  }
  JsonDocument doc;
  doc["success"] = false;
  doc["error"] = message;
  chunk_writer::ChunkWriter writer(request, this->out_, sizeof(this->out_), status_line(code));
  serializeJson(doc, writer);
  writer.finish();
}

// 200 with `doc`, a chunk at a time. A failed allocation drops members silently and what is left
// would still serialize: that answer is a 503, as for a read the loop task never took.
void WebAutomationEditor::send_doc_(AsyncWebServerRequest *request, const JsonDocument &doc) {
  if (doc.overflowed()) {
    ESP_LOGW(TAG, "An answer did not fit the heap");
    this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
    return;
  }
  chunk_writer::ChunkWriter writer(request, this->out_, sizeof(this->out_));
  serializeJson(doc, writer);
  writer.finish();
}

// By hand, like the other statuses send() does not know: it would go out as a 500, which
// reads as a device fault rather than a request to make again.
void WebAutomationEditor::send_busy_(AsyncWebServerRequest *request) {
  this->send_status_(request, "503 Service Unavailable", nullptr, R"({"success":false,"error":"Device busy"})");
}

// Into the answer buffer, not the heap: the change is made, and its answer must not hang on memory.
// The message is a literal with nothing to escape.
void WebAutomationEditor::send_success_(AsyncWebServerRequest *request, const char *message, uint32_t id,
                                        const bool *persisted) {
  char id_part[24] = "";
  if (id != 0)
    snprintf(id_part, sizeof(id_part), R"(,"id":%u)", static_cast<unsigned>(id));
  snprintf(this->out_, sizeof(this->out_), R"({"success":true,"message":"%s"%s%s})", message, id_part,
           persisted == nullptr ? ""
           : *persisted         ? R"(,"persisted":true)"
                                : R"(,"persisted":false)");
  request->send(200, "application/json", this->out_);
}

void WebAutomationEditor::send_status_(AsyncWebServerRequest *request, const char *status, const char *allow,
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

// On the loop task, as upstream's web OTA does: the teardown must not race the loop.
void WebAutomationEditor::reboot_() {
  this->set_timeout(100, []() { App.safe_reboot(); });
}

ArduinoJson::Allocator *WebAutomationEditor::json_allocator_() const {
#ifdef USE_PSRAM
  static json::SpiRamAllocator allocator;
  return &allocator;
#else
  return ArduinoJson::detail::DefaultAllocator::instance();
#endif
}

}  // namespace esphome::web_automation_editor
