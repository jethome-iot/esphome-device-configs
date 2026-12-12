#include "meter_file.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <strings.h>
#include <string>

#include "esphome/core/log.h"

namespace esphome::meter_settings {

static const char *const TAG = "meter_settings.file";
static const char *const PGA_NAMES[] = {"1x", "2x", "4x"};

bool valid_turns(float turns) { return std::isfinite(turns) && turns > 0.0f && turns <= MAX_TURNS; }

bool valid_phase_shift(float degrees) { return std::isfinite(degrees); }

const char *pga_name(uint8_t pga) {
  if (pga == PGA_AUTO)
    return "auto";
  return pga < 3 ? PGA_NAMES[pga] : nullptr;
}

bool parse_pga(const char *text, uint8_t &pga) {
  if (text == nullptr)
    return false;
  if (strcasecmp(text, "auto") == 0) {
    pga = PGA_AUTO;
    return true;
  }
  for (uint8_t code = 0; code < 3; code++) {
    if (strcasecmp(text, PGA_NAMES[code]) == 0) {
      pga = code;
      return true;
    }
  }
  return false;
}

bool parse_phase(const char *text, uint8_t &phase) {
  if (text == nullptr || text[0] == '\0' || text[1] != '\0')
    return false;
  const char letter = static_cast<char>(text[0] & ~0x20);  // upper case
  if (letter < 'A' || letter > 'C')
    return false;
  phase = static_cast<uint8_t>(letter - 'A');
  return true;
}

// A field the record has but cannot use spoils the whole record: half of a calibration is not one.
static bool read_record(JsonObject obj, uint8_t &phase, PhaseRecord &record) {
  if (!parse_phase(obj["phase"].as<const char *>(), phase)) {
    ESP_LOGW(TAG, "A record without a phase A, B or C, skipping");
    return false;
  }
  const char name = phase_letter(phase);
  JsonVariant turns = obj["turns"];
  if (!turns.isUnbound()) {
    if (!turns.is<float>() || !valid_turns(turns.as<float>())) {
      ESP_LOGW(TAG, "Phase %c: turns must be above 0 and at most %.0f, skipping", name, MAX_TURNS);
      return false;
    }
    record.turns = turns.as<float>();
  }
  JsonVariant shift = obj["phase_shift"];
  if (!shift.isUnbound()) {
    if (!shift.is<float>() || !valid_phase_shift(shift.as<float>())) {
      ESP_LOGW(TAG, "Phase %c: phase_shift must be a number of degrees, skipping", name);
      return false;
    }
    record.phase_shift = shift.as<float>();
  }
  JsonVariant pga = obj["pga"];
  if (!pga.isUnbound()) {
    uint8_t code;
    if (!pga.is<const char *>() || !parse_pga(pga.as<const char *>(), code)) {
      ESP_LOGW(TAG, "Phase %c: pga must be auto, 1x, 2x or 4x, skipping", name);
      return false;
    }
    record.pga = code;
  }
  if (record.empty()) {
    ESP_LOGW(TAG, "Phase %c: the record sets nothing, skipping", name);
    return false;
  }
  return true;
}

// What the table cannot hold and a write would drop: a key this version does not know.
template<size_t N> static bool unknown_keys(JsonObject obj, const char *const (&known)[N]) {
  for (JsonPair pair : obj) {
    // JsonString compares by length too, so a key with a NUL in it is not taken for a known one.
    if (std::none_of(std::begin(known), std::end(known), [&pair](const char *k) { return pair.key() == k; }))
      return true;
  }
  return false;
}

bool MeterFile::parse_json(JsonObject root, uint32_t /*version*/) {
  static const char *const ROOT_KEYS[] = {"version", "records"};
  static const char *const RECORD_KEYS[] = {"phase", "turns", "phase_shift", "pga"};
  this->table_.fill(PhaseRecord{});
  this->whole_ = true;
  if (!root["records"].is<JsonArray>()) {
    ESP_LOGE(TAG, "'records' must be an array");
    return false;
  }
  // The loader reads a version that is not a number as this firmware's: look at the field itself.
  // A file without one is taken as this version, as the loader does.
  JsonVariant stored = root["version"];
  if (!stored.isUnbound() && (!stored.is<uint32_t>() || stored.as<uint32_t>() != config_json::SETTINGS_FILE_VERSION)) {
    ESP_LOGW(TAG, "A version this firmware does not read");
    this->whole_ = false;
  }
  if (unknown_keys(root, ROOT_KEYS)) {
    ESP_LOGW(TAG, "A key this firmware does not know");
    this->whole_ = false;
  }
  JsonArray records = root["records"];
  std::array<bool, PHASES> seen{};
  for (JsonObject obj : records) {
    uint8_t phase;
    PhaseRecord record;
    if (!read_record(obj, phase, record)) {
      this->whole_ = false;
      continue;
    }
    if (unknown_keys(obj, RECORD_KEYS)) {
      ESP_LOGW(TAG, "Phase %c: a key this firmware does not know", phase_letter(phase));
      this->whole_ = false;
    }
    if (seen[phase]) {
      ESP_LOGW(TAG, "Phase %c is listed twice, keeping the last record", phase_letter(phase));
      this->whole_ = false;
    }
    seen[phase] = true;
    this->table_[phase] = record;
  }
  return true;
}

void MeterFile::write_json(JsonObject root, uint32_t version) {
  JsonArray records = root["records"].to<JsonArray>();
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    const PhaseRecord &record = this->table_[phase];
    if (record.empty())
      continue;
    JsonObject obj = records.add<JsonObject>();
    obj["phase"] = std::string(1, phase_letter(phase));
    if (record.turns.has_value())
      obj["turns"] = *record.turns;
    if (record.phase_shift.has_value())
      obj["phase_shift"] = *record.phase_shift;
    if (record.pga.has_value())
      obj["pga"] = pga_name(*record.pga);
  }
}

size_t MeterFile::size() {
  size_t count = 0;
  for (const auto &record : this->table_)
    count += record.empty() ? 0 : 1;
  return count;
}

void MeterFile::reset() {
  this->table_.fill(PhaseRecord{});
  this->mark_dirty();
}

}  // namespace esphome::meter_settings
