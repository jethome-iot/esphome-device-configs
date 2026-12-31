#include "web_climate_editor.h"
#include <ArduinoJson.h>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <vector>
#include "esphome/components/chunk_writer/chunk_writer.h"
#include "esphome/components/climate_hub/entity_lookup.h"
#include "esphome/components/climate_hub/enums.h"
#include "esphome/components/climate_hub/param_table.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#ifdef USE_PSRAM
#include "esphome/components/json/json_util.h"
#endif
#ifdef USE_ESP32
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::web_climate_editor {

using climate_hub::ClimateConfig;
using climate_hub::ControllerRuntime;
using climate_hub::GainSet;
using climate_hub::Result;

static const char *const TAG = "web_climate_editor";
static const char *const NOT_FOUND = "Thermostat not found";
// Whole, as a literal: it answers a heap that just refused, so it must not ask it for anything.
static const char *const LOW_MEMORY = R"({"success":false,"error":"Device is low on memory; try again"})";
// The hub's own words for the same refusal.
static const char *const STORAGE_UNAVAILABLE = "Thermostat storage is not available";

// clang-format off
static const Route ROUTES[] = {
    {"list", RouteId::LIST, false},
    {"get", RouteId::GET, false},
    {"status", RouteId::STATUS, false},
    {"entities", RouteId::ENTITIES, false},
    {"schema", RouteId::SCHEMA, false},
    {"ping", RouteId::PING, false},
    {"save", RouteId::SAVE, true},
    {"import", RouteId::IMPORT, true},
    {"delete", RouteId::DELETE, true},
    {"enable", RouteId::ENABLE, true},
    {"setpoint", RouteId::SETPOINT, true},
    {"preset", RouteId::PRESET, true},
    {"autotune", RouteId::AUTOTUNE, true},
    {"gains", RouteId::GAINS, false},
    {"gains/add", RouteId::GAINS_ADD, true},
    {"gains/rename", RouteId::GAINS_RENAME, true},
    {"gains/delete", RouteId::GAINS_DELETE, true},
    {"gains/apply", RouteId::GAINS_APPLY, true},
    {"gains/derive", RouteId::GAINS_DERIVE, true},
};
// clang-format on

// The modes /schema offers, for the thermostat and, after "keep", for a preset.
static const climate_hub::HubMode MODES[] = {climate_hub::HubMode::OFF, climate_hub::HubMode::HEAT,
                                             climate_hub::HubMode::COOL};

// The preset picked last, by its key and by the name a client shows; both "" for none.
static void set_active_preset(JsonObject obj, const ClimateConfig &config) {
  const climate_hub::PresetConfig *active = config.find_preset(config.active_preset);
  obj["active_preset"] = active != nullptr ? active->key : "";
  obj["active_preset_name"] = active != nullptr ? active->name : "";
}

// JSON has no NaN: a reading the device does not have is null.
static void set_or_null(JsonObject obj, const char *key, float value) {
  if (std::isnan(value)) {
    obj[key] = nullptr;
  } else {
    obj[key] = value;
  }
}

// What the client sends as String(value), and nothing strtod would take besides: no nan, inf,
// hex or surrounding blanks.
static bool is_decimal(const std::string &text) {
  auto digit = [&text](size_t i) { return i < text.size() && text[i] >= '0' && text[i] <= '9'; };
  size_t i = 0;
  if (i < text.size() && (text[i] == '+' || text[i] == '-'))
    i++;
  size_t digits = 0;
  for (; digit(i); i++)
    digits++;
  if (i < text.size() && text[i] == '.') {
    for (i++; digit(i); i++)
      digits++;
  }
  if (digits == 0)
    return false;
  if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
    i++;
    if (i < text.size() && (text[i] == '+' || text[i] == '-'))
      i++;
    if (!digit(i))
      return false;
    while (digit(i))
      i++;
  }
  return i == text.size();
}

static void set_gains(JsonObject obj, const climate_hub::PidGains &gains) {
  obj["kp"] = gains.kp;
  obj["ki"] = gains.ki;
  obj["kd"] = gains.kd;
}

// A thermostat's last calibration since boot: where it is, how far it got and what it found.
static void set_autotune(JsonObject obj, const climate_hub::AutotuneRun &run, uint64_t now) {
  using climate_hub::AutotuneState;
  const climate_hub::PidAutotuner &tuner = run.tuner();
  // The run's own, not the thermostat's: a target moved since ended it and must not move its chart.
  const float setpoint = run.setpoint();
  obj["state"] = climate_hub::enums::autotune_state_to_string(run.state());
  obj["reason"] = climate_hub::enums::autotune_end_to_string(run.reason());
  obj["direction"] = climate_hub::enums::direction_to_string(run.direction());
  obj["rule"] = climate_hub::enums::autotune_rule_to_string(run.rule());
  obj["setpoint"] = setpoint;
  // Which way the relay goes now and the reading that turns it, while it runs and has a reading.
  const bool live = run.running() && tuner.started();
  if (live) {
    // Heating, the positive side closes the relay; cooling, the negative one.
    const bool on = tuner.positive() == (run.direction() == climate_hub::Direction::HEAT);
    obj["phase"] = on ? "on" : "off";
    obj["aim"] = setpoint - tuner.target_error();
  } else {
    obj["phase"] = nullptr;
    obj["aim"] = nullptr;
  }
  obj["swings"] = tuner.phase_count();
  obj["elapsed_s"] = run.elapsed_ms(now) / 1000;
  JsonArray extremes = obj["extremes"].to<JsonArray>();
  for (const climate_hub::PidAutotuner::Extreme &extreme : tuner.extremes()) {
    JsonObject row = extremes.add<JsonObject>();
    row["at_s"] = extreme.ms / 1000;
    row["temperature"] = setpoint - extreme.error;
  }
  const bool found = run.state() == AutotuneState::SUCCEEDED;
  set_or_null(obj, "ku", found ? tuner.ku() : NAN);
  set_or_null(obj, "pu", found ? tuner.pu() : NAN);
  JsonArray flags = obj["flags"].to<JsonArray>();
  if (run.asymmetric())
    flags.add("asymmetric");
  if (run.uneven())
    flags.add("uneven");
  if (run.clamped())
    flags.add("clamped");
  set_gains(obj["old"].to<JsonObject>(), run.old_gains());
  if (found) {
    set_gains(obj["new"].to<JsonObject>(), run.new_gains());
  } else {
    obj["new"] = nullptr;
  }
  obj["persisted"] = run.persisted();
  // The gain set the result went into, as it is named now; null before, and when none was saved.
  if (run.saved_n() != 0) {
    JsonObject set = obj["set"].to<JsonObject>();
    set["n"] = run.saved_n();
    set["name"] = run.saved_name();
  } else {
    obj["set"] = nullptr;
  }
}

// The listing's JSON, a set at a time, so no more than one is held: the sets of a thermostat have
// no limit. `pause` runs every few lines, to let the other tasks in.
static bool write_sets(climate_hub::GainSetReader &reader, uint32_t after, uint32_t limit,
                       const std::function<bool(const char *, size_t)> &put, const std::function<void()> &pause) {
  static const char HEAD[] = R"({"success":true,"sets":[)";
  if (!put(HEAD, sizeof(HEAD) - 1))
    return false;
  uint32_t count = 0;
  uint32_t read = 0;
  bool more = false;
  GainSet set;
  std::string piece;
  while (reader.next(&set)) {
    if (++read % 32 == 0)
      pause();
    if (set.n <= after)
      continue;
    if (count == limit) {
      more = true;
      break;
    }
    JsonDocument doc;
    climate_hub::serialize_gain_set(doc.to<JsonObject>(), set);
    piece.assign(count == 0 ? "" : ",");
    std::string object;
    serializeJson(doc, object);
    piece += object;
    if (!put(piece.data(), piece.size()))
      return false;
    count++;
  }
  const char *tail = more ? R"(],"more":true})" : R"(],"more":false})";
  return put(tail, strlen(tail));
}

// What a gain set route answers: its message, and the set it made or changed.
static std::string set_json(const char *message, const GainSet *set) {
  JsonDocument doc;
  doc["success"] = true;
  doc["message"] = message;
  if (set != nullptr)
    climate_hub::serialize_gain_set(doc["set"].to<JsonObject>(), *set);
  std::string json;
  serializeJson(doc, json);
  return json;
}

// `"Living Room" and "Floor"`: the thermostats by the names a person knows them by.
static std::string names_of(const climate_hub::ClimateHub &hub, const std::vector<std::string> &ids) {
  std::string names;
  for (size_t i = 0; i < ids.size(); i++) {
    const ClimateConfig *config = hub.store().get(ids[i]);
    names += std::string(i == 0 ? "" : " and ") + "\"" + (config != nullptr ? config->name : ids[i]) + "\"";
  }
  return names;
}

// What a change did besides itself, for the end of its message: the waiting thermostats that
// started on a relay or a climate entity it freed. The warning, when there is one, comes after it.
static std::string started_note(const climate_hub::ClimateHub &hub, const Result &result) {
  return result.started.empty() ? "" : "; " + names_of(hub, result.started) + " started";
}

static std::string success_json(const std::string &message) {
  JsonDocument doc;
  doc["success"] = true;
  doc["message"] = message;
  std::string json;
  serializeJson(doc, json);
  return json;
}

// web_server_idf knows a handful of codes and turns every other one into a 500. A 405 is
// written by check_method_, which adds the Allow header.
static const char *status_line(int code) {
  switch (code) {
    case 413:
      return "413 Payload Too Large";
    case 503:
      return "503 Service Unavailable";
    case 507:
      return "507 Insufficient Storage";
    default:
      return nullptr;
  }
}

std::string home_assistant_version(const char *client_info) {
  static const char PREFIX[] = "Home Assistant ";
  if (client_info == nullptr || strncmp(client_info, PREFIX, sizeof(PREFIX) - 1) != 0)
    return "";
  const char *version = client_info + sizeof(PREFIX) - 1;
  if (std::isdigit(static_cast<unsigned char>(*version)) == 0)
    return "";
  size_t length = 0;
  while (std::isalnum(static_cast<unsigned char>(version[length])) != 0 || version[length] == '.')
    length++;
  return std::string(version, length);
}

// The versions of the Home Assistant instances connected now.
static void add_home_assistant_versions(JsonArray versions) {
#ifdef USE_API
  if (api::global_api_server == nullptr)
    return;
  for (const auto &client : api::global_api_server->active_clients()) {
    if (client->is_marked_for_removal() || !client->is_authenticated())
      continue;
    const std::string version = home_assistant_version(client->get_name());
    if (!version.empty())
      versions.add(version);
  }
#endif
}

void WebClimateEditor::setup() {
  this->base_->init();
  this->base_->add_handler(&this->guard_);
}

void WebClimateEditor::dump_config() {
  ESP_LOGCONFIG(TAG, "Web Climate Editor:");
  ESP_LOGCONFIG(TAG, "  API: %s/api/", this->url_prefix_.c_str());
}

std::string WebClimateEditor::url_(AsyncWebServerRequest *request) const {
#ifdef USE_ESP32
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  return std::string(request->url_to(buf));
#else
  return request->url();
#endif
}

// The route @p url names, or nullptr. The name is the whole tail: "list/" is not a list.
const Route *WebClimateEditor::route_for_(const std::string &url) const {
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

// The whole prefix, so a name that is no route is this API's 404: unclaimed, the server would
// close the socket without an answer.
bool WebClimateEditor::canHandle(AsyncWebServerRequest *request) const {
  const std::string url = this->url_(request);
  return url == this->url_prefix_ || url.starts_with(this->url_prefix_ + "/");
}

void WebClimateEditor::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                  size_t total) {
  if (index == 0) {
    this->reset_body_();
    this->body_total_ = total;
    this->body_too_large_ = total > climate_hub::CONFIG_MAX_BYTES;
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

void WebClimateEditor::handleRequest(AsyncWebServerRequest *request) {
  const std::string url = this->url_(request);
  // Verbose, not debug: the editor polls the list and the status every few seconds.
  ESP_LOGV(TAG, "Handling request: %s", url.c_str());
  // The buffer is this request's only if it is complete and sized for it.
  if (this->body_total_ != request->contentLength() || this->body_received_ != this->body_total_)
    this->reset_body_();
  const Route *route = this->route_for_(url);
  if (route == nullptr) {
    this->send_error_(request, "Unknown endpoint", 404);
  } else if (this->check_method_(request, *route)) {
    switch (route->id) {
      case RouteId::LIST:
        this->handle_list_(request);
        break;
      case RouteId::GET:
        this->handle_get_(request);
        break;
      case RouteId::STATUS:
        this->handle_status_(request);
        break;
      case RouteId::ENTITIES:
        this->handle_entities_(request);
        break;
      case RouteId::SCHEMA:
        this->handle_schema_(request);
        break;
      case RouteId::PING:
        request->send(200, "application/json", R"({"status":"ok"})");
        break;
      case RouteId::SAVE:
        this->handle_document_(request, false);
        break;
      case RouteId::IMPORT:
        this->handle_document_(request, true);
        break;
      case RouteId::DELETE:
        this->handle_delete_(request);
        break;
      case RouteId::ENABLE:
        this->handle_enable_(request);
        break;
      case RouteId::SETPOINT:
        this->handle_setpoint_(request);
        break;
      case RouteId::PRESET:
        this->handle_preset_(request);
        break;
      case RouteId::AUTOTUNE:
        this->handle_autotune_(request);
        break;
      case RouteId::GAINS:
        this->handle_gains_(request);
        break;
      case RouteId::GAINS_ADD:
        this->handle_gains_add_(request);
        break;
      case RouteId::GAINS_RENAME:
        this->handle_gains_rename_(request);
        break;
      case RouteId::GAINS_DELETE:
        this->handle_gains_delete_(request);
        break;
      case RouteId::GAINS_APPLY:
        this->handle_gains_apply_(request);
        break;
      case RouteId::GAINS_DERIVE:
        this->handle_gains_derive_(request);
        break;
    }
  }
  this->reset_body_();
}

// Releases the buffer rather than keep a request's worth of heap between calls.
void WebClimateEditor::reset_body_() {
  if (this->body_ != nullptr)
    this->json_allocator_()->deallocate(this->body_);
  this->body_ = nullptr;
  this->body_total_ = 0;
  this->body_received_ = 0;
  this->body_too_large_ = false;
  this->body_no_memory_ = false;
}

bool WebClimateEditor::check_method_(AsyncWebServerRequest *request, const Route &route) {
  if (request->method() == (route.mutating ? HTTP_POST : HTTP_GET))
    return true;
  const char *allow = route.mutating ? "POST" : "GET";
  ESP_LOGW(TAG, "Refusing %s on a %s-only route", route.name, allow);
  this->send_status_(request, "405 Method Not Allowed", allow, R"({"success":false,"error":"Method not allowed"})");
  return false;
}

// Present and a slug: an id is a file name and a key a preset's slug, and "Living Room" is a name.
bool WebClimateEditor::read_slug_(AsyncWebServerRequest *request, const char *name, std::string &value) {
  if (!request->hasParam(name)) {
    this->send_error_(request, std::string("Missing ") + name + " parameter");
    return false;
  }
  value = request->getParam(name)->value();
  if (climate_hub::slugify_id(value) != value) {
    this->send_error_(request, std::string("Invalid ") + name + " parameter");
    return false;
  }
  return true;
}

// "true" or "false" and nothing else: "1" or "yes" is more likely a typo than a choice.
bool WebClimateEditor::read_bool_(AsyncWebServerRequest *request, const char *name, bool &value) {
  const std::string &text = request->getParam(name)->value();
  value = text == "true";
  if (value || text == "false")
    return true;
  this->send_error_(request, std::string("Invalid ") + name + " parameter");
  return false;
}

bool WebClimateEditor::read_number_(AsyncWebServerRequest *request, float &value) {
  if (!request->hasParam("value")) {
    this->send_error_(request, "Missing value parameter");
    return false;
  }
  const std::string &text = request->getParam("value")->value();
  const double parsed = is_decimal(text) ? strtod(text.c_str(), nullptr) : NAN;
  if (!std::isfinite(parsed)) {
    this->send_error_(request, "Invalid value parameter");
    return false;
  }
  // Out of a float's range the cast is undefined; the hub clamps into the visual range anyway.
  value = static_cast<float>(std::max(-static_cast<double>(FLT_MAX), std::min(static_cast<double>(FLT_MAX), parsed)));
  return true;
}

// Digits and nothing else: no sign, no blanks, nothing strtoul would skip.
bool WebClimateEditor::read_count_(AsyncWebServerRequest *request, const char *name, uint32_t min, uint32_t max,
                                   uint32_t &value) {
  if (!request->hasParam(name)) {
    this->send_error_(request, std::string("Missing ") + name + " parameter");
    return false;
  }
  const std::string &text = request->getParam(name)->value();
  uint64_t parsed = 0;
  bool valid = !text.empty() && text.size() <= 10;
  for (char c : text) {
    valid = valid && c >= '0' && c <= '9';
    parsed = parsed * 10 + static_cast<uint64_t>(c - '0');
  }
  if (!valid || parsed < min || parsed > max) {
    this->send_error_(request, std::string("Invalid ") + name + " parameter");
    return false;
  }
  value = static_cast<uint32_t>(parsed);
  return true;
}

// Parsed here, on the server task: one object with a string in it, which a nesting limit keeps
// shallow on this task's small stack.
bool WebClimateEditor::read_set_name_(AsyncWebServerRequest *request, bool required, std::string &name) {
  name.clear();
  if (this->body_too_large_) {
    this->send_error_(request, "Request body over 8 KiB", 413);
    return false;
  }
  if (this->body_no_memory_) {
    ESP_LOGW(TAG, "No room for a %u-byte body", static_cast<unsigned>(this->body_total_));
    this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
    return false;
  }
  if (this->body_ == nullptr) {
    if (required)
      this->send_error_(request, "Empty request body");
    return !required;
  }
  JsonDocument doc(this->json_allocator_());
  const DeserializationError parsed = deserializeJson(doc, static_cast<const char *>(this->body_), this->body_received_,
                                                      DeserializationOption::NestingLimit(2));
  if (parsed == DeserializationError::NoMemory) {
    this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
    return false;
  }
  if (parsed) {
    this->send_error_(request, std::string("JSON parse error: ") + parsed.c_str());
    return false;
  }
  if (!doc.is<JsonObject>()) {
    this->send_error_(request, "The body must be a JSON object");
    return false;
  }
  JsonVariantConst value = doc["name"];
  if (!value.isNull() && !value.is<const char *>()) {
    this->send_error_(request, "name must be a string");
    return false;
  }
  name = value.isNull() ? "" : value.as<std::string>();
  return true;
}

// --- Reads: each one a single job on the loop task, which owns the documents and the claims ---

void WebClimateEditor::handle_list_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  const bool ran = this->hub_->run_on_loop([&]() {
    doc["success"] = true;
    doc["count"] = this->hub_->store().size();
    doc["max_controllers"] = this->hub_->max_controllers();
    JsonArray rows = doc["controllers"].to<JsonArray>();
    for (const auto &config : this->hub_->store().all()) {
      JsonObject row = rows.add<JsonObject>();
      row["id"] = config->id;
      row["name"] = config->name;
      row["enabled"] = config->enabled;
      row["kind"] = climate_hub::enums::control_kind_to_string(config->kind);
      row["mode"] = climate_hub::enums::mode_to_string(config->mode);
      row["sensor_id"] = config->sensor_id;
      row["heat_relay_id"] = config->heat.relay_id;
      row["cool_relay_id"] = config->cool.relay_id;
      row["running"] = this->hub_->is_running(config->id);
      // An editor that has the document open sees the device move it on: a calibration, an
      // applied gain set or an import.
      row["revision"] = config->revision;
      // Why it waits, as the Save, the enable or the boot found it, for a client that was not there.
      row["waiting"] = this->hub_->waiting_reason(config->id);
      set_active_preset(row, *config);
    }
    // Home Assistant 2026.7 and older shows thermostats alike in their object id as one entity,
    // which the editor warns of while one is connected. A failed hub runs this off the loop, where
    // the API's clients are not safe to read, and has no thermostat to warn of.
    JsonArray versions = doc["home_assistant"].to<JsonArray>();
    if (!this->hub_->is_failed())
      add_home_assistant_versions(versions);
    return true;
  });
  this->answer_doc_(request, ran, 200, "", doc);
}

void WebClimateEditor::handle_get_(AsyncWebServerRequest *request) {
  std::string id;
  if (!this->read_id_(request, id))
    return;
  std::string json;
  std::string error;
  int code = 200;
  const bool ran = this->hub_->run_on_loop([&]() {
    const ClimateConfig *config = this->hub_->store().get(id);
    if (config == nullptr) {
      code = 404;
      error = NOT_FOUND;
      return true;
    }
    // The bare document, not an envelope: what save takes back.
    JsonDocument doc;
    config->serialize(doc.to<JsonObject>());
    serializeJson(doc, json);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

void WebClimateEditor::handle_status_(AsyncWebServerRequest *request) {
  std::string only;
  if (request->hasParam("id") && !this->read_id_(request, only))
    return;
  JsonDocument doc;
  std::string error;
  int code = 200;
  const bool ran = this->hub_->run_on_loop([&]() {
    if (!only.empty() && this->hub_->store().get(only) == nullptr) {
      code = 404;
      error = NOT_FOUND;
      return true;
    }
    const uint64_t now = this->hub_->now_ms();
    doc["success"] = true;
    JsonArray rows = doc["controllers"].to<JsonArray>();
    for (const auto &config : this->hub_->store().all()) {
      if (!only.empty() && config->id != only)
        continue;
      const ControllerRuntime *runtime = this->hub_->runtime(config->id);
      JsonObject row = rows.add<JsonObject>();
      row["id"] = config->id;
      row["running"] = runtime != nullptr;
      row["waiting"] = this->hub_->waiting_reason(config->id);
      row["action"] =
          climate_hub::enums::action_to_string(runtime != nullptr ? runtime->action() : climate_hub::HubAction::OFF);
      row["fault"] =
          climate_hub::enums::fault_to_string(runtime != nullptr ? runtime->fault() : climate_hub::HubFault::NONE);
      // A stopped thermostat still reports its room, read off the sensor itself.
      set_or_null(
          row, "current_temperature",
          runtime != nullptr ? runtime->entity()->current_temperature : this->hub_->sensor_reading(config->sensor_id));
      set_or_null(row, "sensor_age_s", runtime != nullptr ? runtime->sensor_age_s(now) : NAN);
      row["setpoint"] = config->setpoint;
      // Kept while stopped, as the target is: the label comes back with the entity.
      set_active_preset(row, *config);
      row["min_temperature"] = config->visual.min_temperature;
      row["max_temperature"] = config->visual.max_temperature;
      row["step"] = config->visual.step;
      if (config->kind == climate_hub::ControlKind::BANG_BANG) {
        row["switch_low"] = config->switch_low();
        row["switch_high"] = config->switch_high();
      }
      row["heat_duty"] = runtime != nullptr ? runtime->heat_duty() : 0.f;
      row["cool_duty"] = runtime != nullptr ? runtime->cool_duty() : 0.f;
      row["heat_relay_on"] = runtime != nullptr && runtime->heat_relay_on();
      row["cool_relay_on"] = runtime != nullptr && runtime->cool_relay_on();
      row["heat_relay_wait"] = climate_hub::enums::relay_wait_to_string(
          runtime != nullptr ? runtime->heat_relay_wait() : climate_hub::RelayWait::NONE);
      row["cool_relay_wait"] = climate_hub::enums::relay_wait_to_string(
          runtime != nullptr ? runtime->cool_relay_wait() : climate_hub::RelayWait::NONE);
      if (runtime != nullptr && config->kind == climate_hub::ControlKind::PID) {
        JsonObject pid = row["pid"].to<JsonObject>();
        // Whose gains the terms come from.
        pid["direction"] = climate_hub::enums::direction_to_string(runtime->pid_direction());
        set_or_null(pid, "error", runtime->pid().error());
        set_or_null(pid, "proportional", runtime->pid().proportional_term());
        set_or_null(pid, "integral", runtime->pid().integral_term());
        set_or_null(pid, "derivative", runtime->pid().derivative_term());
        // Without it a tuning panel reads the scaled terms as a PID that lost its gains.
        pid["in_deadband"] = runtime->pid().in_deadband();
      }
      // Kept after the run ends, stopped or not, until the next one, a delete or a reboot.
      if (const climate_hub::AutotuneRun *run = this->hub_->autotune(config->id))
        set_autotune(row["autotune"].to<JsonObject>(), *run, now);
    }
    return true;
  });
  this->answer_doc_(request, ran, code, error, doc);
}

// A job too: which relay a running thermostat holds is the loop task's to know.
void WebClimateEditor::handle_entities_(AsyncWebServerRequest *request) {
  std::string json;
  const bool ran = this->hub_->run_on_loop([&]() {
    JsonDocument doc;
    doc["success"] = true;
    JsonArray sensors = doc["sensors"].to<JsonArray>();
    JsonArray switches = doc["switches"].to<JsonArray>();
#ifdef USE_SENSOR
    for (auto *entity : App.get_sensors()) {
      // Only what a thermostat may run on: the hub refuses the rest.
      if (entity->is_internal() || !climate_hub::reports_celsius(*entity) || climate_hub::is_mqtt_subscription(*entity))
        continue;
      JsonObject row = sensors.add<JsonObject>();
      row["object_id"] = climate_hub::object_id_of(*entity);
      row["name"] = entity->get_name_progmem().ram_ref().c_str();
      row["unit"] = entity->get_unit_of_measurement_ref().c_str();
    }
#endif
#ifdef USE_SWITCH
    for (auto *entity : App.get_switches()) {
      if (!climate_hub::is_output_switch(*entity))
        continue;
      const std::string object_id = climate_hub::object_id_of(*entity);
      JsonObject row = switches.add<JsonObject>();
      row["object_id"] = object_id;
      row["name"] = entity->get_name_progmem().ram_ref().c_str();
      row["claimed_by"] = this->hub_->claimed_by(object_id);
    }
#endif
    serializeJson(doc, json);
    return true;
  });
  this->answer_(request, ran, 200, "", json);
}

// Build-time data only, so it stays on the server task: the codec clamps against this very
// table, and the form it draws cannot offer what the device would change.
void WebClimateEditor::handle_schema_(AsyncWebServerRequest *request) {
  JsonDocument doc;
  JsonArray kinds = doc["kinds"].to<JsonArray>();
  for (auto kind : {climate_hub::ControlKind::PID, climate_hub::ControlKind::BANG_BANG})
    kinds.add(climate_hub::enums::control_kind_to_string(kind));
  JsonArray modes = doc["modes"].to<JsonArray>();
  for (auto mode : MODES)
    modes.add(climate_hub::enums::mode_to_string(mode));
  JsonArray faults = doc["faults"].to<JsonArray>();
  for (auto fault : {climate_hub::HubFault::NONE, climate_hub::HubFault::SENSOR_STALE, climate_hub::HubFault::OVERTEMP,
                     climate_hub::HubFault::RELAY_CONTESTED})
    faults.add(climate_hub::enums::fault_to_string(fault));
  doc["max_controllers"] = this->hub_->max_controllers();
  doc["name_max_length"] = climate_hub::NAME_MAX_LENGTH;
  // A preset's name follows name_max_length; its target, the thermostat's visual range.
  JsonObject presets = doc["presets"].to<JsonObject>();
  presets["max_count"] = climate_hub::PRESET_MAX_COUNT;
  JsonArray preset_modes = presets["modes"].to<JsonArray>();
  preset_modes.add(climate_hub::PRESET_MODE_KEEP);
  for (auto mode : MODES)
    preset_modes.add(climate_hub::enums::mode_to_string(mode));
  JsonArray standard = presets["standard"].to<JsonArray>();
  for (const climate_hub::StandardPreset &preset : climate_hub::STANDARD_PRESETS)
    standard.add(preset.name);
  JsonObject params = doc["params"].to<JsonObject>();
  for (size_t i = 0; i < climate_hub::PARAM_COUNT; i++) {
    const climate_hub::ParamDesc &param = climate_hub::PARAMS[i];
    JsonArray group =
        params[param.group].is<JsonArray>() ? params[param.group].as<JsonArray>() : params[param.group].to<JsonArray>();
    JsonObject entry = group.add<JsonObject>();
    entry["key"] = param.key;
    entry["label"] = param.label;
    entry["unit"] = param.unit;
    entry["group"] = param.group;
    entry["def"] = param.def;
    entry["min"] = param.min;
    entry["max"] = param.max;
    entry["step"] = param.step;
    entry["integer"] = param.integer;
    entry["kind"] = param.kind;
    entry["hint"] = param.hint;
  }
  std::string json;
  serializeJson(doc, json);
  request->send(200, "application/json", json.c_str());
}

// --- Writes: the checks and the change go over together, so the answer is what happened ---

// save and import: a document in the body, and the answer says what the hub made of it.
void WebClimateEditor::handle_document_(AsyncWebServerRequest *request, bool importing) {
  if (this->body_too_large_) {
    this->send_error_(request, "Request body over 8 KiB", 413);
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
  // A failed hub runs a job in place, on this task's small stack, only to refuse the write:
  // answer before parsing. The hub fails only in its setup, before the server starts.
  if (this->hub_->is_failed()) {
    this->send_error_(request, STORAGE_UNAVAILABLE, 500);
    return;
  }
  std::string json;
  std::string error;
  int code = 400;
  bool low_memory = false;
  // Parsed on the loop task too: its stack has the room, the server task's has little.
  const bool ran = this->hub_->run_on_loop([&]() {
    JsonDocument doc(this->json_allocator_());
    const DeserializationError parsed =
        deserializeJson(doc, static_cast<const char *>(this->body_), this->body_received_);
    if (parsed == DeserializationError::NoMemory) {
      low_memory = true;
      return true;
    }
    if (parsed) {
      error = std::string("JSON parse error: ") + parsed.c_str();
      return true;
    }
    ClimateConfig config;
    // An import names the thermostat it brings back, so its id is required.
    if (!config.deserialize(doc.as<JsonObject>(), importing, &error))
      return true;
    // A save's id picks the thermostat to replace, none or "" creates one; an import's
    // replaces one or creates it under that id.
    const std::string id = config.id;
    const bool replaces = !id.empty() && this->hub_->store().get(id) != nullptr;
    // The revision the form was read at, when it sends one: a form read before a calibration
    // wrote new gains would write the old ones back.
    optional<uint32_t> revision;
    if (doc["revision"].is<uint32_t>())
      revision = doc["revision"].as<uint32_t>();
    const Result result = importing    ? this->hub_->restore(config)
                          : id.empty() ? this->hub_->create(config)
                                       : this->hub_->update(id, config, revision);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    std::string message = !replaces ? "Thermostat created" : importing ? "Thermostat replaced" : "Thermostat updated";
    message += started_note(*this->hub_, result);
    if (!result.warning.empty())
      message += "; " + result.warning;
    JsonDocument answer;
    answer["success"] = true;
    answer["message"] = message;
    answer["id"] = id.empty() ? result.id : id;
    // Saved enabled but not running: a client should not have to parse the message for that.
    if (!result.warning.empty())
      answer["warning"] = result.warning;
    serializeJson(answer, json);
    return true;
  });
  if (ran && low_memory) {
    this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
    return;
  }
  this->answer_(request, ran, code, error, json);
}

void WebClimateEditor::handle_delete_(AsyncWebServerRequest *request) {
  std::string id;
  if (!this->read_id_(request, id))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = this->hub_->remove(id);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    JsonDocument answer;
    answer["success"] = true;
    // The hub blanks a file it cannot unlink; this is the rarer case where that failed too.
    answer["message"] = std::string(result.persisted ? "Thermostat deleted"
                                                     : "Thermostat deleted; its file could not be removed, so it "
                                                       "comes back at the next boot") +
                        started_note(*this->hub_, result);
    // As on /enable, so a client need not parse the message for it.
    answer["persisted"] = result.persisted;
    serializeJson(answer, json);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

void WebClimateEditor::handle_enable_(AsyncWebServerRequest *request) {
  std::string id;
  if (!this->read_id_(request, id))
    return;
  if (!request->hasParam("value")) {
    this->send_error_(request, "Missing value parameter");
    return;
  }
  bool enabled = false;
  bool take_over = false;
  if (!this->read_bool_(request, "value", enabled))
    return;
  if (request->hasParam("take_over") && !this->read_bool_(request, "take_over", take_over))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = this->hub_->set_enabled(id, enabled, take_over);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    std::string message = enabled ? "Thermostat enabled" : "Thermostat disabled";
    // Who a take-over stored disabled, then who started on a relay or an entity it freed.
    if (!result.stopped.empty())
      message += "; " + names_of(*this->hub_, result.stopped) + " stopped";
    message += started_note(*this->hub_, result);
    if (!result.warning.empty())
      message += "; " + result.warning;
    JsonDocument answer;
    answer["success"] = true;
    answer["message"] = message;
    answer["persisted"] = result.persisted;
    // Stored enabled but not running, as a Save answers it.
    if (!result.warning.empty())
      answer["warning"] = result.warning;
    serializeJson(answer, json);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

// Running or not: a stopped thermostat has no entity to set a target through.
void WebClimateEditor::handle_setpoint_(AsyncWebServerRequest *request) {
  std::string id;
  float value = NAN;
  if (!this->read_id_(request, id) || !this->read_number_(request, value))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = this->hub_->set_setpoint(id, value);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    json = success_json("Setpoint updated");
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

// Running or not, as for the target: a stopped thermostat runs in it when it starts.
void WebClimateEditor::handle_preset_(AsyncWebServerRequest *request) {
  std::string id;
  std::string key;
  if (!this->read_id_(request, id) || !this->read_slug_(request, "key", key))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = this->hub_->apply_preset(id, key);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    JsonDocument answer;
    answer["success"] = true;
    answer["message"] = "Preset applied";
    // As on /enable: a newer firmware's file keeps what it had.
    answer["persisted"] = result.persisted;
    serializeJson(answer, json);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

// value=true starts a calibration, value=false cancels the one that runs.
void WebClimateEditor::handle_autotune_(AsyncWebServerRequest *request) {
  std::string id;
  if (!this->read_id_(request, id))
    return;
  if (!request->hasParam("value")) {
    this->send_error_(request, "Missing value parameter");
    return;
  }
  bool start = false;
  if (!this->read_bool_(request, "value", start))
    return;
  // Optional: the mode's relay is the one a calibration swings.
  optional<climate_hub::Direction> direction;
  if (request->hasParam("direction")) {
    climate_hub::Direction parsed;
    if (!climate_hub::enums::direction_from_string(request->getParam("direction")->value(), &parsed)) {
      this->send_error_(request, "Invalid direction parameter");
      return;
    }
    direction = parsed;
  }
  // The dashboard preselects ZN PI; a client that names none gets it too.
  climate_hub::AutotuneRule rule = climate_hub::AutotuneRule::ZN_PI;
  if (request->hasParam("rule") &&
      !climate_hub::enums::autotune_rule_from_string(request->getParam("rule")->value(), &rule)) {
    this->send_error_(request, "Invalid rule parameter");
    return;
  }
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = start ? this->hub_->start_autotune(id, direction, rule) : this->hub_->cancel_autotune(id);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    json = success_json(start ? "Calibration started" : "Calibration cancelled");
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

// --- Gain sets ---

// The file is opened on the loop task and read here, a set at a time: a thermostat's sets have no
// limit, so the listing never holds them all.
void WebClimateEditor::handle_gains_(AsyncWebServerRequest *request) {
  std::string id;
  if (!this->read_id_(request, id))
    return;
  uint32_t after = 0;
  uint32_t limit = climate_hub::GAIN_SET_PAGE_MAX;
  if (request->hasParam("after") && !this->read_count_(request, "after", 0, UINT32_MAX, after))
    return;
  if (request->hasParam("limit") && !this->read_count_(request, "limit", 1, climate_hub::GAIN_SET_PAGE_MAX, limit))
    return;
  std::unique_ptr<climate_hub::GainSetReader> reader;
  std::string error;
  int code = 200;
  const bool ran = this->hub_->run_on_loop([&]() {
    Result result;
    reader = this->hub_->open_gain_sets(id, &result);
    if (reader == nullptr) {
      code = result.code;
      error = result.error;
    }
    return true;
  });
  if (!ran || reader == nullptr) {
    this->answer_(request, ran, code, error, "");
    return;
  }
  this->send_sets_(request, *reader, after, limit);
}

void WebClimateEditor::send_sets_(AsyncWebServerRequest *request, climate_hub::GainSetReader &reader, uint32_t after,
                                  uint32_t limit) {
#ifdef USE_ESP32
  // A fixed buffer, as web_file_browser's listing: nothing reaches the wire until it first fills,
  // so a short listing still goes out whole, as any other answer. RAMAllocator answers an empty
  // pointer on a short heap, where new, nothrow or not, aborts the firmware on ESP-IDF.
  static const size_t OUT_CHUNK = 4096;
  auto buffer = RAMAllocator<char>(RAMAllocator<char>::PREFER_INTERNAL).make_unique_array_for_overwrite(OUT_CHUNK + 1);
  if (buffer == nullptr) {
    this->send_error_(request, "Out of memory", 500);
    return;
  }
  char *out = buffer.get();
  httpd_req_t *req = *request;
  size_t used = 0;
  bool sent = true;
  bool streamed = false;
  auto put = [&](const char *data, size_t len) {
    while (sent && len > 0) {
      const size_t room = std::min(OUT_CHUNK - used, len);
      memcpy(out + used, data, room);
      used += room;
      data += room;
      len -= room;
      if (used == OUT_CHUNK) {
        if (!streamed)
          httpd_resp_set_type(req, "application/json");
        sent = httpd_resp_send_chunk(req, out, used) == ESP_OK;
        streamed = true;
        used = 0;
        vTaskDelay(1);
      }
    }
    return sent;
  };
  write_sets(reader, after, limit, put, [] { vTaskDelay(1); });
  if (!streamed) {
    // No NUL inside: the serializer escapes control characters.
    out[used] = '\0';
    request->send(200, "application/json", out);
    return;
  }
  // Once a chunk has gone out the answer cannot become an error: a cut one does not parse.
  if (sent && used > 0)
    httpd_resp_send_chunk(req, out, used);
  httpd_resp_send_chunk(req, nullptr, 0);
#else
  std::string json;
  write_sets(
      reader, after, limit,
      [&json](const char *data, size_t len) {
        json.append(data, len);
        return true;
      },
      [] {});
  this->send_json_(request, 200, json);
#endif
}

void WebClimateEditor::handle_gains_add_(AsyncWebServerRequest *request) {
  std::string id;
  if (!this->read_id_(request, id))
    return;
  optional<climate_hub::Direction> direction;
  if (request->hasParam("direction")) {
    climate_hub::Direction parsed;
    if (!climate_hub::enums::direction_from_string(request->getParam("direction")->value(), &parsed)) {
      this->send_error_(request, "Invalid direction parameter");
      return;
    }
    direction = parsed;
  }
  std::string name;
  if (!this->read_set_name_(request, false, name))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    GainSet set;
    const Result result = this->hub_->add_gain_set(id, direction, name, &set);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    json = set_json("Gain set saved", &set);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

void WebClimateEditor::handle_gains_rename_(AsyncWebServerRequest *request) {
  std::string id;
  uint32_t n = 0;
  if (!this->read_id_(request, id) || !this->read_count_(request, "set", 1, UINT32_MAX, n))
    return;
  std::string name;
  if (!this->read_set_name_(request, true, name))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    GainSet set;
    const Result result = this->hub_->rename_gain_set(id, n, name, &set);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    json = set_json("Gain set renamed", &set);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

void WebClimateEditor::handle_gains_delete_(AsyncWebServerRequest *request) {
  std::string id;
  uint32_t n = 0;
  if (!this->read_id_(request, id) || !this->read_count_(request, "set", 1, UINT32_MAX, n))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = this->hub_->delete_gain_set(id, n);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    json = set_json("Gain set deleted", nullptr);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

// An applied set moves the revision as a calibration does; the answer says where to, so the page
// that applied it can Save again without reloading.
static void set_applied(JsonDocument &answer, const climate_hub::ClimateHub &hub, const std::string &id,
                        const Result &result, const char *message) {
  const ClimateConfig *config = hub.store().get(id);
  // As a Save words it, in the rare case the thermostat could not go on.
  std::string text = message + started_note(hub, result);
  if (!result.warning.empty())
    text += "; " + result.warning;
  answer["message"] = text;
  answer["revision"] = config != nullptr ? config->revision : 0;
  answer["persisted"] = result.persisted;
  if (!result.warning.empty())
    answer["warning"] = result.warning;
}

void WebClimateEditor::handle_gains_apply_(AsyncWebServerRequest *request) {
  std::string id;
  uint32_t n = 0;
  if (!this->read_id_(request, id) || !this->read_count_(request, "set", 1, UINT32_MAX, n))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    const Result result = this->hub_->apply_gain_set(id, n);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    JsonDocument answer;
    answer["success"] = true;
    set_applied(answer, *this->hub_, id, result, "Gain set applied");
    serializeJson(answer, json);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

void WebClimateEditor::handle_gains_derive_(AsyncWebServerRequest *request) {
  std::string id;
  uint32_t n = 0;
  if (!this->read_id_(request, id) || !this->read_count_(request, "set", 1, UINT32_MAX, n))
    return;
  if (!request->hasParam("rule")) {
    this->send_error_(request, "Missing rule parameter");
    return;
  }
  climate_hub::AutotuneRule rule;
  if (!climate_hub::enums::autotune_rule_from_string(request->getParam("rule")->value(), &rule)) {
    this->send_error_(request, "Invalid rule parameter");
    return;
  }
  bool apply = false;
  if (request->hasParam("apply") && !this->read_bool_(request, "apply", apply))
    return;
  std::string name;
  if (!this->read_set_name_(request, false, name))
    return;
  std::string json;
  std::string error;
  int code = 400;
  const bool ran = this->hub_->run_on_loop([&]() {
    GainSet set;
    const Result result = this->hub_->derive_gain_set(id, n, rule, apply, name, &set);
    if (!result.ok) {
      code = result.code;
      error = result.error;
      return true;
    }
    JsonDocument answer;
    answer["success"] = true;
    answer["message"] = "Gain set derived";
    climate_hub::serialize_gain_set(answer["set"].to<JsonObject>(), set);
    if (apply)
      set_applied(answer, *this->hub_, id, result, "Gain set derived and applied");
    serializeJson(answer, json);
    return true;
  });
  this->answer_(request, ran, code, error, json);
}

// --- Answers ---

void WebClimateEditor::answer_(AsyncWebServerRequest *request, bool ran, int code, const std::string &error,
                               const std::string &json) {
  if (!ran) {
    // Nothing was read or written, so the same call can simply be made again.
    this->send_error_(request, "Device busy", 503);
  } else if (!error.empty()) {
    this->send_error_(request, error, code);
  } else {
    this->send_json_(request, 200, json);
  }
}

// The same, for an answer that grows with the thermostats: `doc` goes out a chunk at a time, so
// it never needs a block of its own size, and one a failed allocation cut short is a 503.
void WebClimateEditor::answer_doc_(AsyncWebServerRequest *request, bool ran, int code, const std::string &error,
                                   const JsonDocument &doc) {
  if (!ran || !error.empty()) {
    this->answer_(request, ran, code, error, "");
  } else if (doc.overflowed()) {
    ESP_LOGW(TAG, "An answer did not fit the heap");
    this->send_status_(request, "503 Service Unavailable", nullptr, LOW_MEMORY);
  } else {
    chunk_writer::ChunkWriter writer(request, this->out_, sizeof(this->out_));
    serializeJson(doc, writer);
    writer.finish();
  }
}

void WebClimateEditor::send_json_(AsyncWebServerRequest *request, int code, const std::string &json) {
  const char *status = status_line(code);
  if (status == nullptr) {
    request->send(code, "application/json", json.c_str());
  } else {
    this->send_status_(request, status, nullptr, json.c_str());
  }
}

void WebClimateEditor::send_error_(AsyncWebServerRequest *request, const std::string &message, int code) {
  JsonDocument doc;
  doc["success"] = false;
  doc["error"] = message;
  std::string json;
  serializeJson(doc, json);
  this->send_json_(request, code, json);
}

void WebClimateEditor::send_status_(AsyncWebServerRequest *request, const char *status, const char *allow,
                                    const char *body) {
#ifdef USE_ESP32
  // By hand because AsyncWebServerRequest::send() turns every status it does not know into a
  // 500, and because httpd_resp_set_hdr() keeps the pointer it is given rather than a copy:
  // the status and the header are literals, and the body is sent before this returns.
  httpd_req_t *req = *request;
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "application/json");
  if (allow != nullptr)
    httpd_resp_set_hdr(req, "Allow", allow);
  httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
#else
  auto *response =
      request->beginResponse(atoi(status), "application/json", reinterpret_cast<const uint8_t *>(body), strlen(body));
  if (allow != nullptr)
    response->addHeader("Allow", allow);
  request->send(response);
#endif
}

ArduinoJson::Allocator *WebClimateEditor::json_allocator_() const {
#ifdef USE_PSRAM
  static json::SpiRamAllocator allocator;
  return &allocator;
#else
  return ArduinoJson::detail::DefaultAllocator::instance();
#endif
}

}  // namespace esphome::web_climate_editor
