#include "slot_config.h"
#include <algorithm>
#include <cinttypes>
#include "esphome/components/mqtt_config/mqtt_record.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::mqtt_subscriptions {

static const char *const TAG = "mqtt_subscriptions";

static const char *const KIND_MESSAGE = "'kind' must be 'sensor', 'binary_sensor' or 'text_sensor'";
static const char *const DECIMALS_MESSAGE = "'decimals' must be a whole number from 0 to 4";
// The longest unknown key a body's refusal names; past it, the refusal names none.
static const size_t UNKNOWN_KEY_SHOWN_MAX = 64;

const char *kind_key(SlotKind kind) {
  switch (kind) {
    case SlotKind::BINARY_SENSOR:
      return "binary_sensor";
    case SlotKind::TEXT_SENSOR:
      return "text_sensor";
    case SlotKind::SENSOR:
    default:
      return "sensor";
  }
}

// Compared where it lies in the document: a hand-written file may give any length.
static bool parse_kind(JsonString text, SlotKind &kind) {
  for (SlotKind candidate : {SlotKind::SENSOR, SlotKind::BINARY_SENSOR, SlotKind::TEXT_SENSOR}) {
    if (text == kind_key(candidate)) {
      kind = candidate;
      return true;
    }
  }
  return false;
}

static char to_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

static bool is_ascii_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string trim_ascii(const std::string &text) {
  size_t begin = 0, end = text.size();
  while (begin < end && is_ascii_space(text[begin]))
    begin++;
  while (end > begin && is_ascii_space(text[end - 1]))
    end--;
  return text.substr(begin, end - begin);
}

void SlotConfig::normalize() {
  if (this->topic.empty()) {
    *this = SlotConfig{};
    return;
  }
  if (this->kind != SlotKind::SENSOR) {
    this->unit.clear();
    this->decimals = DEFAULT_DECIMALS;
  }
  if (this->kind != SlotKind::BINARY_SENSOR) {
    this->payload_on = "ON";
    this->payload_off = "OFF";
  }
}

bool SlotConfig::operator==(const SlotConfig &other) const {
  return this->enabled == other.enabled && this->name == other.name && this->topic == other.topic &&
         this->kind == other.kind && this->json_path == other.json_path && this->unit == other.unit &&
         this->decimals == other.decimals && this->payload_on == other.payload_on &&
         this->payload_off == other.payload_off;
}

void SlotConfig::to_json(JsonObject obj) const {
  obj["enabled"] = this->enabled;
  obj["name"] = this->name;
  obj["topic"] = this->topic;
  obj["kind"] = kind_key(this->kind);
  obj["json_path"] = this->json_path;
  obj["unit"] = this->unit;
  obj["decimals"] = this->decimals;
  obj["payload_on"] = this->payload_on;
  obj["payload_off"] = this->payload_off;
}

namespace {
struct TextField {
  const char *key;
  std::string SlotConfig::*field;
  size_t max;
  int kind;  // the one kind that keeps the field, as normalize() has it; -1 for every kind
};
}  // namespace

// The string fields and the longest each may be. A save holds them to these; a file written by hand
// past them could hold a string as long as itself, and a copy of it a block that large, which the
// heap may not have in one piece: such an entry goes before anything of it is copied. A field the
// slot's kind does not keep is not copied at all.
static const TextField TEXT_FIELDS[] = {
    {"name", &SlotConfig::name, SLOT_NAME_MAX, -1},
    {"topic", &SlotConfig::topic, TOPIC_MAX, -1},
    {"json_path", &SlotConfig::json_path, JSON_PATH_MAX, -1},
    {"unit", &SlotConfig::unit, UNIT_MAX, static_cast<int>(SlotKind::SENSOR)},
    {"payload_on", &SlotConfig::payload_on, PAYLOAD_STATE_MAX, static_cast<int>(SlotKind::BINARY_SENSOR)},
    {"payload_off", &SlotConfig::payload_off, PAYLOAD_STATE_MAX, static_cast<int>(SlotKind::BINARY_SENSOR)},
};

// `text` without the ASCII spaces at either end, still in the document.
static JsonString trimmed(JsonString text) {
  const char *p = text.c_str();
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && is_ascii_space(p[begin]))
    begin++;
  while (end > begin && is_ascii_space(p[end - 1]))
    end--;
  return JsonString(p + begin, end - begin);
}

std::string read_slot(JsonObjectConst obj, Source source, SlotConfig &out) {
  SlotConfig slot;
  bool has_enabled = false;
  bool has_kind = false;
  // A file's kind first, wherever it stands, to know which fields it keeps; a bad one is refused
  // in the loop.
  SlotKind kind = slot.kind;
  if (source == Source::FILE && obj["kind"].is<const char *>())
    parse_kind(obj["kind"].as<JsonString>(), kind);
  for (JsonPairConst kv : obj) {
    // Compared in the document, not copied: a file's key can be as long as the file.
    const JsonString key = kv.key();
    JsonVariantConst value = kv.value();
    // The slot number is the caller's; the rest is what a GET answers and the dashboard may echo.
    if (key == "slot" || key == "pending" || key == "status" || key == "entity")
      continue;
    const TextField *text = nullptr;
    for (const TextField &field : TEXT_FIELDS) {
      if (key == field.key)
        text = &field;
    }
    if (text != nullptr) {
      if (!value.is<const char *>())
        return std::string("'") + text->key + "' must be a string";
      JsonString string = value.as<JsonString>();
      if (text->field == &SlotConfig::name)
        string = trimmed(string);
      size_t keep = string.size();
      if (source == Source::FILE) {
        if (text->kind >= 0 && text->kind != static_cast<int>(kind))
          continue;
        if (string.size() > text->max)
          return std::string("'") + text->key + "' is over " + std::to_string(text->max) + " bytes";
      } else if (keep > text->max) {
        // A body runs to 4 KiB and its copy comes before any room check: one byte past the limit
        // gets the same refusal from validate_slot(), or is reset with a field the kind drops.
        keep = text->max + 1;
      }
      // Straight to std::string: a NUL would end a C string early, and validation refuses it.
      slot.*(text->field) = std::string(string.c_str(), keep);
    } else if (key == "enabled") {
      if (!value.is<bool>())
        return "'enabled' must be true or false";
      slot.enabled = value.as<bool>();
      has_enabled = true;
    } else if (key == "kind") {
      if (!value.is<const char *>() || !parse_kind(value.as<JsonString>(), slot.kind))
        return KIND_MESSAGE;
      has_kind = true;
    } else if (key == "decimals") {
      // int64_t, so 260 is refused for its range rather than read as a wrapped 4.
      if (!value.is<int64_t>())
        return DECIMALS_MESSAGE;
      slot.decimals = value.as<int64_t>();
    } else if (source == Source::BODY) {
      // Not copied whole: the key may take most of the body.
      if (key.size() > UNKNOWN_KEY_SHOWN_MAX)
        return "A key over " + std::to_string(UNKNOWN_KEY_SHOWN_MAX) + " bytes is not a slot field";
      return "'" + std::string(key.c_str(), key.size()) + "' is not a slot field";
    }
  }
  if (source == Source::BODY) {
    if (!has_enabled)
      return "'enabled' must be true or false";
    if (!has_kind)
      return KIND_MESSAGE;
  }
  out = std::move(slot);
  return "";
}

bool json_path_valid(const std::string &path) {
  size_t segments = 1;
  bool segment_empty = true;
  for (char c : path) {
    if (c == '.') {
      if (segment_empty)
        return false;
      segments++;
      segment_empty = true;
    } else {
      segment_empty = false;
    }
  }
  return !segment_empty && segments <= JSON_PATH_SEGMENTS;
}

static bool payload_state_fits(const std::string &value) { return !value.empty() && value.size() <= PAYLOAD_STATE_MAX; }

bool equal_ignoring_case(const std::string &a, const std::string &b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return to_lower(x) == to_lower(y); });
}

std::string validate_slot(const SlotConfig &slot, const std::vector<std::string> &units) {
  if (slot.name.empty())
    return "'name' is required";
  if (slot.name.size() > SLOT_NAME_MAX)
    return "'name' is over 32 bytes";
  if (!mqtt_config::is_text(slot.name))
    return "'name' must be text without control characters";
  // web_server addresses an entity as <domain>/<name>, and upstream refuses a '/' in names.
  if (slot.name.find('/') != std::string::npos)
    return "'name' cannot contain '/'";

  const std::string &topic = slot.topic;
  if (topic.empty())
    return "'topic' is required";
  if (topic.size() > TOPIC_MAX)
    return "'topic' is over 128 bytes";
  if (!mqtt_config::is_text(topic))
    return "'topic' must be text without control characters";
  if (topic.front() == ' ' || topic.back() == ' ')
    return "'topic' cannot start or end with a space";
  if (topic.find_first_of("+#") != std::string::npos)
    return "'topic' cannot contain '+' or '#': a slot takes one topic";

  if (!slot.json_path.empty()) {
    if (slot.json_path.size() > JSON_PATH_MAX)
      return "'json_path' is over 64 bytes";
    if (!mqtt_config::is_text(slot.json_path))
      return "'json_path' must be text without control characters";
    if (!json_path_valid(slot.json_path))
      return "'json_path' must be up to 6 keys separated by '.'";
  }

  if (slot.kind == SlotKind::SENSOR) {
    if (!slot.unit.empty() && std::find(units.begin(), units.end(), slot.unit) == units.end())
      return "'unit' is not one this firmware offers";
    if (slot.decimals < 0 || slot.decimals > DECIMALS_MAX)
      return DECIMALS_MESSAGE;
  }

  if (slot.kind == SlotKind::BINARY_SENSOR) {
    // Whole literals, as every fixed message here, so the dashboard can match them verbatim.
    if (!payload_state_fits(slot.payload_on))
      return "'payload_on' must be 1 to 32 bytes";
    if (!mqtt_config::is_text(slot.payload_on))
      return "'payload_on' must be text without control characters";
    if (!payload_state_fits(slot.payload_off))
      return "'payload_off' must be 1 to 32 bytes";
    if (!mqtt_config::is_text(slot.payload_off))
      return "'payload_off' must be text without control characters";
    if (equal_ignoring_case(slot.payload_on, slot.payload_off))
      return "'payload_on' and 'payload_off' must differ";
  }
  return "";
}

std::string object_id_of(const std::string &name) {
  std::string id(name.size(), '_');
  std::transform(name.begin(), name.end(), id.begin(), [](char c) { return to_sanitized_char(to_snake_case_char(c)); });
  return id;
}

SlotFile::Status parse_failure_status(DeserializationError error) {
  return error == DeserializationError::NoMemory ? SlotFile::Status::FAILED : SlotFile::Status::UNREADABLE;
}

SlotFile parse_file(const char *data, size_t len, size_t max_slots) {
  SlotFile out;
  out.slots.assign(max_slots, SlotConfig{});
  out.status = SlotFile::Status::UNREADABLE;
  if (len > FILE_MAX)
    return out;
  Document document;
  if (const DeserializationError error = deserializeJson(document.doc, data, len); error) {
    out.status = parse_failure_status(error);
    return out;
  }
  JsonObjectConst root = document.doc.as<JsonObjectConst>();
  JsonVariantConst version = root["version"];
  if (root.isNull() || !version.is<int64_t>() || version.as<int64_t>() < 1)
    return out;
  if (version.as<int64_t>() > FILE_VERSION) {
    out.status = SlotFile::Status::NEWER;
    return out;
  }
  JsonVariantConst slots = root["slots"];
  if (!slots.is<JsonArrayConst>())
    return out;

  std::vector<bool> seen(max_slots, false);
  // A line per dropped entry up to a few, then one count: a file of a thousand bad entries would
  // otherwise hold the loop on the logger past the watchdog, at every boot.
  size_t dropped = 0;
  const auto named = [&dropped]() { return ++dropped <= DROPPED_LOGGED; };
  for (JsonVariantConst entry : slots.as<JsonArrayConst>()) {
    JsonObjectConst obj = entry.as<JsonObjectConst>();
    JsonVariantConst number = obj["slot"];
    if (obj.isNull() || !number.is<int64_t>()) {
      if (named())
        ESP_LOGW(TAG, "A slot entry without a slot number was dropped");
      continue;
    }
    const int64_t slot_number = number.as<int64_t>();
    if (slot_number < 1 || slot_number > static_cast<int64_t>(max_slots)) {
      if (named())
        ESP_LOGW(TAG, "Slot %" PRId64 " is past the %u this firmware has; it goes at the next save", slot_number,
                 static_cast<unsigned>(max_slots));
      continue;
    }
    const size_t index = static_cast<size_t>(slot_number - 1);
    if (seen[index]) {
      if (named())
        ESP_LOGW(TAG, "Slot %" PRId64 " is listed twice; the first entry stands", slot_number);
      continue;
    }
    SlotConfig slot;
    if (std::string error = read_slot(obj, Source::FILE, slot); !error.empty()) {
      if (named())
        ESP_LOGW(TAG, "Slot %" PRId64 " was dropped: %s", slot_number, error.c_str());
      continue;
    }
    slot.normalize();
    out.slots[index] = std::move(slot);
    seen[index] = true;
  }
  if (dropped > DROPPED_LOGGED)
    ESP_LOGW(TAG, "%u more slot entries were dropped", static_cast<unsigned>(dropped - DROPPED_LOGGED));
  out.status = SlotFile::Status::OK;
  return out;
}

Serialized serialize_file(const std::vector<SlotConfig> &slots, std::string &out, size_t limit,
                          const std::function<size_t()> &room) {
  Document document;
  return serialize_into(document.doc, slots, out, limit, room);
}

Serialized serialize_into(JsonDocument &doc, const std::vector<SlotConfig> &slots, std::string &out, size_t limit,
                          const std::function<size_t()> &room) {
  JsonObject root = doc.to<JsonObject>();
  root["version"] = FILE_VERSION;
  JsonArray list = root["slots"].to<JsonArray>();
  for (size_t i = 0; i < slots.size(); i++) {
    if (slots[i].empty())
      continue;
    JsonObject obj = list.add<JsonObject>();
    obj["slot"] = i + 1;
    slots[i].to_json(obj);
  }
  if (doc.overflowed())
    return Serialized::NO_MEMORY;
  // Measured first: a text over the limit takes no memory, and one under it is written into a
  // block of its own size instead of growing by doubling.
  const size_t size = measureJson(doc);
  if (size > limit)
    return Serialized::TOO_LARGE;
  // Asked again here: without PSRAM the document may have come out of the block the text was to have.
  if (room && size >= room())
    return Serialized::NO_MEMORY;
  out.clear();
  out.reserve(size);
  serializeJson(doc, out);
  return Serialized::OK;
}

}  // namespace esphome::mqtt_subscriptions
