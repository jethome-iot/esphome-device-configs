#include "automation_config.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "entity_lookup.h"
#include "esphome/core/log.h"

namespace esphome::automations {

static const char *const TAG = "automations";

// UINT32_MAX is the scheduler's SCHEDULER_DONT_RUN sentinel: set_timeout with it cancels the
// pending item instead of scheduling one, which would strand the run forever. Stay one below.
static constexpr uint32_t MAX_DELAY_MS = SCHEDULER_DONT_RUN - 1;

// A number in a cron field, read as strtol reads one: white space and a sign before the digits,
// nothing after them; 0 to 255.
static bool safe_parse_uint8(std::string_view text, uint8_t &out) {
  size_t i = 0;
  while (i < text.size() && isspace(static_cast<unsigned char>(text[i])))
    i++;
  bool negative = false;
  if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
    negative = text[i] == '-';
    i++;
  }
  if (i == text.size())
    return false;
  uint32_t value = 0;
  for (; i < text.size(); i++) {
    if (text[i] < '0' || text[i] > '9')
      return false;
    value = std::min<uint32_t>(value * 10 + static_cast<uint32_t>(text[i] - '0'), 256);
  }
  if (value > 255 || (negative && value != 0))
    return false;
  out = static_cast<uint8_t>(value);
  return true;
}

// A number the file does not carry would read back as 0 and be stored as such.
static bool read_float(const JsonObject &obj, const char *key, float &out) {
  if (obj[key].isNull() || !obj[key].is<float>()) {
    ESP_LOGE(TAG, "Missing %s", key);
    return false;
  }
  out = obj[key].as<float>();
  return true;
}

// A range nothing can be inside would never fire and never be noticed.
static bool ordered_range(float min, float max) {
  if (min <= max)
    return true;
  ESP_LOGE(TAG, "min_threshold %g is above max_threshold %g", min, max);
  return false;
}

static bool refuse_text(std::string *error, const std::string &why) {
  ESP_LOGE(TAG, "%s", why.c_str());
  if (error != nullptr)
    *error = why;
  return false;
}

// A string the rule carries, read where the document holds it: one that is not a string, or is
// longer than its key takes, is refused with the reason before anything copies it. Absent reads as
// "". The view ends where the document's string does, at a NUL.
static bool read_text(JsonVariantConst value, const char *key, size_t max_bytes, std::string_view &out,
                      std::string *error) {
  out = "";
  if (value.isNull())
    return true;
  if (!value.is<const char *>())
    return refuse_text(error, std::string("\"") + key + "\" is not a string");
  const JsonString text = value.as<JsonString>();
  if (text.size() > max_bytes)
    return refuse_text(error, std::string("\"") + key + "\" is longer than " + std::to_string(max_bytes) + " bytes");
  out = std::string_view(text.c_str(), text.size());
  return true;
}

// An entity's object id, as the hash the engine keeps of it; absent hashes "", which names no entity.
static bool read_object_id(const JsonObject &obj, uint32_t &out, std::string *error) {
  std::string_view object_id;
  if (!read_text(obj["object_id"], "object_id", OBJECT_ID_MAX_BYTES, object_id, error))
    return false;
  out = fnv1_hash(object_id.data());
  return true;
}

// The longest word an enum has, read off its words: a longer text is none of them.
template<typename E> static size_t longest_word(const char *(*to_string)(E)) {
  static_assert(sizeof(E) == 1, "every value the enum can hold is read");
  size_t longest = 0;
  for (unsigned value = 0; value <= UINT8_MAX; value++)
    longest = std::max(longest, strlen(to_string(static_cast<E>(value))));
  return longest;
}

// A word the engine does not know reads back as a default, and the next save would write that
// default over what the file says: refuse the rule instead and leave the file alone.
template<typename E>
static bool parse_enum(const JsonObject &obj, const char *key, E (*from_string)(const std::string &),
                       const char *(*to_string)(E), E &out, std::string *error) {
  if (obj[key].isNull()) {
    ESP_LOGE(TAG, "Missing %s", key);
    return false;
  }
  std::string_view word;
  if (!read_text(obj[key], key, longest_word(to_string), word, error))
    return false;
  const std::string text(word);
  out = from_string(text);
  if (text != "none" && text == to_string(out))
    return true;
  ESP_LOGE(TAG, "Unknown %s '%s'", key, text.c_str());
  return false;
}

// Helper function to serialize a vector of uint8_t to cron field string
// Outputs compact notation when possible: *, */N, X-Y, or comma-separated
static std::string serialize_cron_field(const std::vector<uint8_t> &values, uint8_t min_val, uint8_t max_val) {
  if (values.empty()) {
    return "*";
  }

  // Make a sorted copy for analysis
  std::vector<uint8_t> sorted_vals = values;
  std::sort(sorted_vals.begin(), sorted_vals.end());

  // Check if this is a full range (all values present)
  size_t full_range_size = static_cast<size_t>(max_val - min_val + 1);
  if (sorted_vals.size() == full_range_size) {
    bool is_full_range = true;
    for (size_t i = 0; i < sorted_vals.size(); i++) {
      if (sorted_vals[i] != min_val + i) {
        is_full_range = false;
        break;
      }
    }
    if (is_full_range) {
      return "*";
    }
  }

  // Check for step pattern starting from min_val (*/N pattern)
  if (sorted_vals.size() >= 2 && sorted_vals[0] == min_val) {
    uint8_t step = sorted_vals[1] - sorted_vals[0];
    if (step > 1) {
      bool is_step_pattern = true;
      // Verify all values follow the step pattern
      for (size_t i = 1; i < sorted_vals.size(); i++) {
        if (sorted_vals[i] - sorted_vals[i - 1] != step) {
          is_step_pattern = false;
          break;
        }
      }
      // Also verify the pattern covers the expected range
      if (is_step_pattern) {
        // Check that last value is the expected one for this step
        uint8_t expected_last = min_val;
        while (expected_last + step <= max_val) {
          expected_last += step;
        }
        if (sorted_vals.back() == expected_last) {
          return "*/" + std::to_string(step);
        }
      }
    }
  }

  // Check for contiguous range (X-Y pattern)
  if (sorted_vals.size() >= 2) {
    bool is_contiguous = true;
    for (size_t i = 1; i < sorted_vals.size(); i++) {
      if (sorted_vals[i] != sorted_vals[i - 1] + 1) {
        is_contiguous = false;
        break;
      }
    }
    if (is_contiguous) {
      return std::to_string(sorted_vals.front()) + "-" + std::to_string(sorted_vals.back());
    }
  }

  // Single value
  if (sorted_vals.size() == 1) {
    return std::to_string(sorted_vals[0]);
  }

  // Fall back to comma-separated list
  std::string result;
  for (size_t i = 0; i < sorted_vals.size(); i++) {
    if (i > 0) {
      result += ",";
    }
    result += std::to_string(sorted_vals[i]);
  }
  return result;
}

// One member of a cron field: *, */N, X-Y, X-Y/N or N. Anything else, or a value outside the
// field, refuses the member: skipping it would store a rule that runs at other times than written.
static bool parse_cron_part(std::string_view part, uint8_t min_val, uint8_t max_val, uint64_t &values) {
  if (part.empty())
    return false;

  std::string_view base_part = part;
  uint8_t step = 1;
  const size_t slash_pos = part.find('/');
  if (slash_pos != std::string_view::npos) {
    base_part = part.substr(0, slash_pos);
    if (!safe_parse_uint8(part.substr(slash_pos + 1), step) || step == 0)
      return false;
  }

  uint8_t range_start = min_val;
  uint8_t range_end = max_val;
  if (base_part != "*") {
    const size_t dash_pos = base_part.find('-');
    if (dash_pos != std::string_view::npos) {
      if (!safe_parse_uint8(base_part.substr(0, dash_pos), range_start) ||
          !safe_parse_uint8(base_part.substr(dash_pos + 1), range_end))
        return false;
    } else {
      if (!safe_parse_uint8(base_part, range_start))
        return false;
      range_end = range_start;
    }
    if (range_start < min_val || range_end > max_val || range_start > range_end)
      return false;
  }

  for (unsigned i = range_start; i <= range_end; i += step)
    values |= uint64_t{1} << i;
  return true;
}

// A whole field: comma-separated members, sorted and unique. Read into the set of its values, so
// it holds each once however often its members repeat it: no field is longer than its range.
static bool deserialize_cron_field(std::string_view field, uint8_t min_val, uint8_t max_val,
                                   std::vector<uint8_t> &result) {
  static_assert(sizeof(uint64_t) * 8 > 60, "the set holds every second");
  result.clear();
  uint64_t values = 0;
  size_t start = 0;
  while (start <= field.size()) {
    size_t comma_pos = field.find(',', start);
    if (comma_pos == std::string_view::npos)
      comma_pos = field.size();
    if (!parse_cron_part(field.substr(start, comma_pos - start), min_val, max_val, values))
      return false;
    start = comma_pos + 1;
  }
  result.reserve(static_cast<size_t>(std::popcount(values)));
  for (unsigned i = min_val; i <= max_val; i++) {
    if ((values >> i) & 1)
      result.push_back(static_cast<uint8_t>(i));
  }
  return true;
}

TriggerConfig::TriggerConfig() : source(SourceTrigger::NONE) { memset(&params, 0, sizeof(params)); }

std::string TriggerConfig::cron_string() const {
  return serialize_cron_field(cron_seconds, 0, 60) + " " + serialize_cron_field(cron_minutes, 0, 59) + " " +
         serialize_cron_field(cron_hours, 0, 23) + " " + serialize_cron_field(cron_days_of_month, 1, 31) + " " +
         serialize_cron_field(cron_months, 1, 12) + " " + serialize_cron_field(cron_days_of_week, 1, 7);
}

void TriggerConfig::serialize(JsonObject &obj) const {
  obj["source"] = EnumUtils::source_trigger_to_string(source);

  switch (source) {
    case SourceTrigger::INPUT:
      obj["type"] = EnumUtils::input_trigger_type_to_string(params.input.type);
      obj["object_id"] = binary_sensor_object_id(params.input.input_id);
      break;
    case SourceTrigger::TEMPERATURE:
      obj["type"] = EnumUtils::temperature_trigger_type_to_string(params.temperature.type);
      obj["object_id"] = sensor_object_id(params.temperature.sensor_id);
      if (params.temperature.type == TypesTemperatureTrigger::BELOW ||
          params.temperature.type == TypesTemperatureTrigger::ABOVE) {
        obj["threshold"] = params.temperature.threshold;
      } else if (params.temperature.type == TypesTemperatureTrigger::RANGE) {
        obj["min_threshold"] = params.temperature.min_threshold;
        obj["max_threshold"] = params.temperature.max_threshold;
      }
      break;
    case SourceTrigger::SWITCH:
      obj["type"] = EnumUtils::switch_trigger_type_to_string(params.switch_trigger.type);
      obj["object_id"] = switch_object_id(params.switch_trigger.switch_id);
      break;
    case SourceTrigger::CRON:
      obj["cron"] = cron_string();
      // The engine reads the expression, not the preset; the preset is the editor's own note
      // about which form it presented, so it is kept when there is one and never invented.
      if (cron_preset.has_value())
        obj["cron_preset"] = EnumUtils::cron_preset_to_string(*cron_preset);
      break;
    case SourceTrigger::STARTUP:
    case SourceTrigger::CONDITION:
    default:
      // Startup and condition carry no extra parameters.
      break;
  }
}

bool TriggerConfig::deserialize(const JsonObject &obj, std::string *error) {
  if (obj["source"].isNull())
    return false;

  if (!parse_enum(obj, "source", EnumUtils::string_to_source_trigger, EnumUtils::source_trigger_to_string, source,
                  error))
    return false;

  switch (source) {
    case SourceTrigger::INPUT: {
      if (!parse_enum(obj, "type", EnumUtils::string_to_input_trigger_type, EnumUtils::input_trigger_type_to_string,
                      params.input.type, error))
        return false;
      if (!read_object_id(obj, params.input.input_id, error))
        return false;
      break;
    }
    case SourceTrigger::TEMPERATURE: {
      if (!parse_enum(obj, "type", EnumUtils::string_to_temperature_trigger_type,
                      EnumUtils::temperature_trigger_type_to_string, params.temperature.type, error))
        return false;
      if (!read_object_id(obj, params.temperature.sensor_id, error))
        return false;

      if (params.temperature.type == TypesTemperatureTrigger::BELOW ||
          params.temperature.type == TypesTemperatureTrigger::ABOVE) {
        if (!read_float(obj, "threshold", params.temperature.threshold))
          return false;
      } else if (params.temperature.type == TypesTemperatureTrigger::RANGE) {
        if (!read_float(obj, "min_threshold", params.temperature.min_threshold) ||
            !read_float(obj, "max_threshold", params.temperature.max_threshold) ||
            !ordered_range(params.temperature.min_threshold, params.temperature.max_threshold))
          return false;
      }
      break;
    }
    case SourceTrigger::SWITCH: {
      if (!parse_enum(obj, "type", EnumUtils::string_to_switch_trigger_type, EnumUtils::switch_trigger_type_to_string,
                      params.switch_trigger.type, error))
        return false;
      if (!read_object_id(obj, params.switch_trigger.switch_id, error))
        return false;
      break;
    }
    case SourceTrigger::CRON: {
      // Read where the document holds it: a copy of the text, or of each field, would be one more
      // block of its length. Nothing but a string reads as six fields.
      if (obj["cron"].isNull())
        return false;
      if (!obj["cron"].is<const char *>())
        return refuse_text(error, "\"cron\" is not a string");
      const JsonString cron = obj["cron"].as<JsonString>();
      const std::string_view cron_str(cron.c_str(), cron.size());

      // "seconds minutes hours days_of_month months days_of_week", a space apart; any past the
      // sixth are only counted.
      std::string_view fields[6];
      size_t field_count = 0;
      size_t start = 0;
      size_t space_pos;
      while ((space_pos = cron_str.find(' ', start)) != std::string_view::npos) {
        if (field_count < 6)
          fields[field_count] = cron_str.substr(start, space_pos - start);
        field_count++;
        start = space_pos + 1;
      }
      // Last field
      if (start < cron_str.size()) {
        if (field_count < 6)
          fields[field_count] = cron_str.substr(start);
        field_count++;
      }

      if (field_count != 6) {
        ESP_LOGE(TAG, "Invalid cron format, expected 6 fields but got %u", static_cast<unsigned>(field_count));
        return false;
      }

      if (!deserialize_cron_field(fields[0], 0, 60, cron_seconds) ||
          !deserialize_cron_field(fields[1], 0, 59, cron_minutes) ||
          !deserialize_cron_field(fields[2], 0, 23, cron_hours) ||
          !deserialize_cron_field(fields[3], 1, 31, cron_days_of_month) ||
          !deserialize_cron_field(fields[4], 1, 12, cron_months) ||
          !deserialize_cron_field(fields[5], 1, 7, cron_days_of_week)) {
        ESP_LOGE(TAG, "Invalid cron '%s': a field cannot be read", cron.c_str());
        return false;
      }

      // A field that matched nothing never fires yet comes back as "*", which reads like
      // "always": refuse the rule rather than store that.
      if (cron_seconds.empty() || cron_minutes.empty() || cron_hours.empty() || cron_days_of_month.empty() ||
          cron_months.empty() || cron_days_of_week.empty()) {
        ESP_LOGE(TAG, "Invalid cron '%s': a field matches no value (would never fire)", cron.c_str());
        return false;
      }

      if (!obj["cron_preset"].isNull()) {
        CronPreset preset;
        if (!parse_enum(obj, "cron_preset", EnumUtils::string_to_cron_preset, EnumUtils::cron_preset_to_string, preset,
                        error))
          return false;
        cron_preset = preset;
      }
      break;
    }
    case SourceTrigger::STARTUP:
    case SourceTrigger::CONDITION:
    default:
      break;
  }

  return true;
}

ConditionConfig::ConditionConfig()
    : type(ConditionType::NONE),
      sensor_id(0),
      state(InputConditionState::TRUE),
      temperature_type(TypesTemperatureCondition::NONE),
      threshold(0.0f),
      min_threshold(0.0f),
      max_threshold(0.0f) {}

void ConditionConfig::serialize(JsonObject &obj) const {
  obj["type"] = EnumUtils::condition_type_to_string(type);

  switch (type) {
    case ConditionType::AND:
    case ConditionType::OR:
    case ConditionType::XOR: {
      JsonArray sub_array = obj["conditions"].to<JsonArray>();
      for (const auto &sub : sub_conditions) {
        JsonObject sub_obj = sub_array.add<JsonObject>();
        sub.serialize(sub_obj);
      }
      break;
    }
    case ConditionType::INPUT:
      obj["object_id"] = binary_sensor_object_id(sensor_id);
      obj["state"] = EnumUtils::input_condition_state_to_string(state);
      break;
    case ConditionType::SWITCH:
      obj["object_id"] = switch_object_id(sensor_id);
      obj["state"] = EnumUtils::input_condition_state_to_string(state);
      break;
    case ConditionType::TEMPERATURE:
      obj["object_id"] = sensor_object_id(sensor_id);
      obj["temperature_type"] = EnumUtils::temperature_condition_type_to_string(temperature_type);
      if (temperature_type == TypesTemperatureCondition::BELOW ||
          temperature_type == TypesTemperatureCondition::ABOVE) {
        obj["threshold"] = threshold;
      } else if (temperature_type == TypesTemperatureCondition::RANGE) {
        obj["min_threshold"] = min_threshold;
        obj["max_threshold"] = max_threshold;
      }
      break;
    default:
      break;
  }
}

bool ConditionConfig::deserialize(const JsonObject &obj, std::string *error) {
  if (obj["type"].isNull())
    return false;

  if (!parse_enum(obj, "type", EnumUtils::string_to_condition_type, EnumUtils::condition_type_to_string, type, error))
    return false;

  switch (type) {
    case ConditionType::AND:
    case ConditionType::OR:
    case ConditionType::XOR: {
      if (!obj["conditions"].isNull()) {
        JsonArray sub_array = obj["conditions"].as<JsonArray>();
        sub_conditions.reserve(sub_array.size());
        for (const auto &sub_obj : sub_array) {
          ConditionConfig sub_condition;
          if (!sub_condition.deserialize(sub_obj.as<JsonObject>(), error))
            return false;
          sub_conditions.push_back(std::move(sub_condition));
        }
      }
      // Fail closed: a group that lost its members would quietly stop gating anything.
      if (sub_conditions.empty()) {
        ESP_LOGE(TAG, "Condition '%s' has no members", EnumUtils::condition_type_to_string(type));
        return false;
      }
      break;
    }
    case ConditionType::INPUT:
    case ConditionType::SWITCH: {
      if (!read_object_id(obj, sensor_id, error))
        return false;
      if (!obj["state"].isNull() && !parse_enum(obj, "state", EnumUtils::string_to_input_condition_state,
                                                EnumUtils::input_condition_state_to_string, state, error))
        return false;
      break;
    }
    case ConditionType::TEMPERATURE: {
      if (!read_object_id(obj, sensor_id, error))
        return false;
      if (!parse_enum(obj, "temperature_type", EnumUtils::string_to_temperature_condition_type,
                      EnumUtils::temperature_condition_type_to_string, temperature_type, error))
        return false;

      if (temperature_type == TypesTemperatureCondition::BELOW ||
          temperature_type == TypesTemperatureCondition::ABOVE) {
        if (!read_float(obj, "threshold", threshold))
          return false;
      } else if (temperature_type == TypesTemperatureCondition::RANGE) {
        if (!read_float(obj, "min_threshold", min_threshold) || !read_float(obj, "max_threshold", max_threshold) ||
            !ordered_range(min_threshold, max_threshold))
          return false;
      }
      break;
    }
    default:
      break;
  }

  return true;
}

static void serialize_climate_step(JsonObject &obj, const ClimateStep &step) {
  if (step.type == TypeClimateAction::SET_PRESET) {
    obj["preset"] = step.preset;
  } else if (step.type == TypeClimateAction::SET_TARGET) {
    obj["target"] = step.target;
  }
}

// What a step needs besides its type. A follow's step holds while the trigger's state lasts, so
// it is a mode or a preset, not a target and not another follow.
static bool deserialize_climate_step(const JsonObject &obj, ClimateStep &out, bool in_follow, std::string *error) {
  if (!parse_enum(obj, "type", EnumUtils::string_to_climate_action_type, EnumUtils::climate_action_type_to_string,
                  out.type, error))
    return false;
  if (in_follow && out.type != TypeClimateAction::TURN_ON && out.type != TypeClimateAction::TURN_OFF &&
      out.type != TypeClimateAction::SET_PRESET) {
    ESP_LOGE(TAG, "A follow takes turn_on, turn_off or set_preset, not '%s'",
             EnumUtils::climate_action_type_to_string(out.type));
    return false;
  }
  switch (out.type) {
    case TypeClimateAction::SET_PRESET: {
      std::string_view preset;
      if (!read_text(obj["preset"], "preset", CLIMATE_ID_MAX_BYTES, preset, error))
        return false;
      if (preset.empty()) {
        ESP_LOGE(TAG, "Missing preset");
        return false;
      }
      out.preset = std::string(preset);
      return true;
    }
    case TypeClimateAction::SET_TARGET:
      return read_float(obj, "target", out.target);
    default:
      return true;
  }
}

static bool deserialize_climate(const JsonObject &obj, ClimateActionConfig &out, std::string *error) {
  std::string_view climate;
  if (!read_text(obj["climate"], "climate", CLIMATE_ID_MAX_BYTES, climate, error))
    return false;
  if (climate.empty()) {
    ESP_LOGE(TAG, "Missing climate");
    return false;
  }
  out.climate = std::string(climate);
  if (!deserialize_climate_step(obj, out.step, false, error))
    return false;
  if (out.step.type != TypeClimateAction::FOLLOW)
    return true;
  const std::pair<const char *, ClimateStep *> branches[] = {{"on", &out.on}, {"off", &out.off}};
  for (const auto &branch : branches) {
    JsonObject value = obj[branch.first].as<JsonObject>();
    if (value.isNull()) {
      ESP_LOGE(TAG, "Missing %s", branch.first);
      return false;
    }
    if (!deserialize_climate_step(value, *branch.second, true, error))
      return false;
  }
  return true;
}

ActionConfig::ActionConfig() : source(SourceAction::NONE) { memset(&params, 0, sizeof(params)); }

void ActionConfig::serialize(JsonObject &obj) const {
  obj["source"] = EnumUtils::source_action_to_string(source);

  switch (source) {
    case SourceAction::SWITCH:
      obj["type"] = EnumUtils::switch_action_type_to_string(params.switch_action.type);
      obj["object_id"] = switch_object_id(params.switch_action.switch_id);
      // Written where it means something, like the temperature thresholds.
      if (params.switch_action.type == TypeSwitchAction::FOLLOW)
        obj["invert"] = params.switch_action.invert;
      break;
    case SourceAction::DELAY:
      obj["delay_ms"] = params.delay.delay_ms;
      break;
    case SourceAction::CLIMATE:
      if (climate == nullptr)
        break;
      obj["type"] = EnumUtils::climate_action_type_to_string(climate->step.type);
      obj["climate"] = climate->climate;
      serialize_climate_step(obj, climate->step);
      if (climate->step.type == TypeClimateAction::FOLLOW) {
        const std::pair<const char *, const ClimateStep *> branches[] = {{"on", &climate->on}, {"off", &climate->off}};
        for (const auto &branch : branches) {
          JsonObject value = obj[branch.first].to<JsonObject>();
          value["type"] = EnumUtils::climate_action_type_to_string(branch.second->type);
          serialize_climate_step(value, *branch.second);
        }
      }
      break;
    default:
      break;
  }
}

bool ActionConfig::deserialize(const JsonObject &obj, std::string *error) {
  if (obj["source"].isNull())
    return false;

  if (!parse_enum(obj, "source", EnumUtils::string_to_source_action, EnumUtils::source_action_to_string, source, error))
    return false;
  climate.reset();

  switch (source) {
    case SourceAction::SWITCH: {
      if (!parse_enum(obj, "type", EnumUtils::string_to_switch_action_type, EnumUtils::switch_action_type_to_string,
                      params.switch_action.type, error))
        return false;
      if (!read_object_id(obj, params.switch_action.switch_id, error))
        return false;
      params.switch_action.invert = obj["invert"].as<bool>();  // absent reads false
      break;
    }
    case SourceAction::DELAY: {
      // delay_s is what every file written before this stored. Read either, write only
      // delay_ms; both clamp, because either used to reach the scheduler as a wrapped uint32.
      const bool in_ms = !obj["delay_ms"].isNull();
      const char *key = in_ms ? "delay_ms" : "delay_s";
      if (obj[key].isNull() || !obj[key].is<double>()) {
        ESP_LOGE(TAG, "Missing %s", key);
        return false;
      }
      const double ms = in_ms ? obj["delay_ms"].as<double>() : obj["delay_s"].as<double>() * 1000;
      const double limit = MAX_DELAY_MS;
      params.delay.delay_ms = static_cast<uint32_t>(ms > 0 ? std::min(ms, limit) : 0.0);
      break;
    }
    case SourceAction::CLIMATE: {
      auto parsed = std::make_shared<ClimateActionConfig>();
      if (!deserialize_climate(obj, *parsed, error))
        return false;
      climate = std::move(parsed);
      return true;
    }
    default:
      break;
  }

  return true;
}

namespace {

// A string's own block, with the allocator's header, as schedules count it: none while it fits
// inside the object.
size_t string_heap(const std::string &text) {
  static const size_t INLINE = std::string().capacity();
  return text.capacity() > INLINE ? text.capacity() + 1 + 2 * sizeof(void *) : 0;
}

size_t condition_heap(const ConditionConfig &condition) {
  size_t bytes = condition.sub_conditions.capacity() * sizeof(ConditionConfig);
  for (const ConditionConfig &sub : condition.sub_conditions)
    bytes += condition_heap(sub);
  return bytes;
}

size_t step_heap(const ClimateStep &step) { return string_heap(step.preset); }

size_t actions_heap(const std::vector<ActionConfig> &actions) {
  size_t bytes = actions.capacity() * sizeof(ActionConfig);
  for (const ActionConfig &action : actions) {
    // make_shared's one block: the config and the count beside it, as the parse counts it.
    if (action.climate != nullptr)
      bytes += CLIMATE_ACTION_BYTES + string_heap(action.climate->climate) + step_heap(action.climate->step) +
               step_heap(action.climate->on) + step_heap(action.climate->off);
  }
  return bytes;
}

}  // namespace

size_t AutomationConfig::heap_bytes() const {
  size_t bytes = sizeof(AutomationConfig) + string_heap(this->name) + string_heap(this->file) +
                 string_heap(this->build_error) + this->triggers.capacity() * sizeof(TriggerConfig);
  for (const TriggerConfig &trigger : this->triggers)
    bytes += trigger.cron_seconds.capacity() + trigger.cron_minutes.capacity() + trigger.cron_hours.capacity() +
             trigger.cron_days_of_month.capacity() + trigger.cron_months.capacity() +
             trigger.cron_days_of_week.capacity();
  return bytes + condition_heap(this->condition) + actions_heap(this->actions) + actions_heap(this->else_actions);
}

size_t AutomationConfig::own_heap_bytes() const {
  return this->heap_bytes() - string_heap(this->file) - string_heap(this->build_error);
}

void AutomationConfig::serialize(JsonObject &obj) const {
  obj["id"] = id;
  obj["name"] = name;
  obj["enabled"] = enabled;
  obj["mode"] = EnumUtils::automation_mode_to_string(mode);

  // Serialize triggers as array (new format)
  JsonArray triggers_array = obj["triggers"].to<JsonArray>();
  for (const auto &trigger : triggers) {
    JsonObject trigger_obj = triggers_array.add<JsonObject>();
    trigger.serialize(trigger_obj);
  }

  // Serialize condition if it exists
  if (condition.is_valid()) {
    JsonObject condition_obj = obj["condition"].to<JsonObject>();
    condition.serialize(condition_obj);
  }

  JsonArray actions_array = obj["actions"].to<JsonArray>();
  for (const auto &action : actions) {
    JsonObject action_obj = actions_array.add<JsonObject>();
    action.serialize(action_obj);
  }

  // Serialize else_actions if they exist
  if (!else_actions.empty()) {
    JsonArray else_actions_array = obj["else_actions"].to<JsonArray>();
    for (const auto &action : else_actions) {
      JsonObject action_obj = else_actions_array.add<JsonObject>();
      action.serialize(action_obj);
    }
  }
}

namespace {

// The conditions a condition holds as deserialize builds them: itself and, in a group, its members.
// `level` is the group depth the condition would have as a group, the top one 1.
void count_conditions(JsonObjectConst condition, RuleCounts &counts, size_t level) {
  counts.conditions++;
  // Read in place: a copy of the text would be a block as long as the value.
  const std::string_view type = condition["type"] | "";
  if (type != "and" && type != "or" && type != "xor")
    return;
  counts.group_depth = std::max(counts.group_depth, level);
  for (JsonVariantConst member : condition["conditions"].as<JsonArrayConst>())
    count_conditions(member.as<JsonObjectConst>(), counts, level + 1);
}

// The same of a condition built: itself and, in a group, its members. serialize() writes the members
// of a group only, so those another type still holds are not in its file. Past MAX_GROUP_DEPTH it
// goes no deeper: a chain of groups however long is counted on a stack of that depth, and refused.
void count_conditions(const ConditionConfig &condition, RuleCounts &counts, size_t level) {
  counts.conditions++;
  if (condition.type != ConditionType::AND && condition.type != ConditionType::OR &&
      condition.type != ConditionType::XOR)
    return;
  counts.group_depth = std::max(counts.group_depth, level);
  if (level > MAX_GROUP_DEPTH)
    return;
  for (const ConditionConfig &member : condition.sub_conditions)
    count_conditions(member, counts, level + 1);
}

bool within(size_t count, size_t limit, const char *what, std::string *past_limit) {
  if (count <= limit)
    return true;
  ESP_LOGE(TAG, "%u %s, more than the %u a rule takes", static_cast<unsigned>(count), what,
           static_cast<unsigned>(limit));
  if (past_limit != nullptr)
    *past_limit = "More than " + std::to_string(limit) + " " + what;
  return false;
}

}  // namespace

// Counted on the document before anything is built, so a rule past the limits asks the heap for
// nothing.
RuleCounts RuleCounts::of(JsonObjectConst obj) {
  RuleCounts counts;
  // Sources read in place, as the condition's type is.
  auto is = [](JsonVariantConst element, std::string_view source) {
    return std::string_view(element["source"] | "") == source;
  };
  // The older format's one `trigger` is one.
  if (!obj["triggers"].isNull()) {
    const JsonArrayConst triggers = obj["triggers"].as<JsonArrayConst>();
    counts.triggers = triggers.size();
    for (JsonVariantConst trigger : triggers)
      counts.cron_triggers += is(trigger, "cron");
  } else if (!obj["trigger"].isNull()) {
    counts.triggers = 1;
    counts.cron_triggers = is(obj["trigger"], "cron");
  }
  const JsonArrayConst actions = obj["actions"].as<JsonArrayConst>();
  const JsonArrayConst else_actions = obj["else_actions"].as<JsonArrayConst>();
  counts.actions = actions.size();
  counts.else_actions = else_actions.size();
  for (const JsonArrayConst &branch : {actions, else_actions})
    for (JsonVariantConst action : branch)
      counts.climate_actions += is(action, "climate");
  if (!obj["condition"].isNull())
    count_conditions(obj["condition"].as<JsonObjectConst>(), counts, 1);
  return counts;
}

RuleCounts RuleCounts::of(const AutomationConfig &config) {
  RuleCounts counts;
  counts.triggers = config.triggers.size();
  for (const TriggerConfig &trigger : config.triggers)
    counts.cron_triggers += trigger.source == SourceTrigger::CRON;
  counts.actions = config.actions.size();
  counts.else_actions = config.else_actions.size();
  for (const auto *branch : {&config.actions, &config.else_actions})
    for (const ActionConfig &action : *branch)
      counts.climate_actions += action.source == SourceAction::CLIMATE;
  // A condition with no type is none, as serialize() leaves it out of the file.
  if (config.condition.is_valid())
    count_conditions(config.condition, counts, 1);
  return counts;
}

bool RuleCounts::within_limits(std::string *past_limit) const {
  return within(this->triggers, MAX_TRIGGERS, "triggers", past_limit) &&
         within(this->actions, MAX_ACTIONS, "actions", past_limit) &&
         within(this->else_actions, MAX_ACTIONS, "else actions", past_limit) &&
         within(this->conditions, MAX_CONDITIONS, "conditions", past_limit);
}

bool RuleCounts::reads_back(std::string *why) const {
  if (this->group_depth <= MAX_GROUP_DEPTH)
    return true;
  ESP_LOGE(TAG, "Conditions nested %u groups deep, more than a file reads back",
           static_cast<unsigned>(this->group_depth));
  if (why != nullptr)
    *why = "Conditions nested more than " + std::to_string(MAX_GROUP_DEPTH) + " groups deep";
  return false;
}

bool AutomationConfig::deserialize(const JsonObject &obj, std::string *error) {
  // Not as<std::string>() on anything else: it would write out a whole object or array as text.
  if (!obj["name"].is<const char *>()) {
    return false;
  }
  if (!RuleCounts::of(obj).within_limits(error))
    return false;

  id = obj["id"] | 0u;  // Optional: old files won't have it, default to 0 (unassigned)
  name = obj["name"].as<std::string>();
  // Absent reads false in ArduinoJson; a rule is worth writing only if it should run.
  enabled = obj["enabled"].isNull() ? true : obj["enabled"].as<bool>();
  if (!obj["mode"].isNull() &&
      !parse_enum(obj, "mode", EnumUtils::string_to_automation_mode, EnumUtils::automation_mode_to_string, mode, error))
    return false;

  // Support both old format (single "trigger") and new format ("triggers" array)
  if (!obj["triggers"].isNull()) {
    // New format: array of triggers
    JsonArray triggers_array = obj["triggers"].as<JsonArray>();
    // One block of the size counted, not the larger one a vector grows into.
    triggers.reserve(triggers_array.size());
    for (const auto &trigger_obj : triggers_array) {
      TriggerConfig trigger;
      if (trigger.deserialize(trigger_obj.as<JsonObject>(), error)) {
        triggers.push_back(std::move(trigger));
      } else {
        ESP_LOGE(TAG, "Failed to load a trigger from the 'triggers' array");
        return false;
      }
    }
  } else if (!obj["trigger"].isNull()) {
    // Old format: single trigger - convert to array with one element
    TriggerConfig trigger;
    if (!trigger.deserialize(obj["trigger"].as<JsonObject>(), error)) {
      ESP_LOGE(TAG, "Failed to load the 'trigger'");
      return false;
    }
    triggers.push_back(std::move(trigger));
  } else {
    // No trigger or triggers field
    ESP_LOGE(TAG, "Automation config missing 'trigger' or 'triggers' field");
    return false;
  }

  // A condition may be absent, but one that is present must parse: a rule built without the
  // gate it was written with would run its actions unconditionally.
  if (!obj["condition"].isNull()) {
    if (!condition.deserialize(obj["condition"].as<JsonObject>(), error)) {
      ESP_LOGE(TAG, "Failed to load the 'condition' (present but malformed)");
      return false;
    }
  }

  if (!obj["actions"].isNull()) {
    JsonArray actions_array = obj["actions"].as<JsonArray>();
    actions.reserve(actions_array.size());
    for (const auto &action_obj : actions_array) {
      ActionConfig action;
      if (action.deserialize(action_obj.as<JsonObject>(), error)) {
        actions.push_back(action);
      } else {
        ESP_LOGE(TAG, "Failed to load an action");
        return false;
      }
    }
  }

  // Deserialize else_actions if they exist (optional)
  if (!obj["else_actions"].isNull()) {
    JsonArray else_actions_array = obj["else_actions"].as<JsonArray>();
    else_actions.reserve(else_actions_array.size());
    for (const auto &action_obj : else_actions_array) {
      ActionConfig action;
      if (action.deserialize(action_obj.as<JsonObject>(), error)) {
        else_actions.push_back(action);
      } else {
        ESP_LOGE(TAG, "Failed to load an else_action");
        return false;
      }
    }
  }

  return true;
}

void AutomationConfigStorage::add_config(AutomationConfig config) {
  configs_.push_back(std::make_unique<AutomationConfig>(std::move(config)));
}

void AutomationConfigStorage::update_config(uint8_t index, AutomationConfig config) {
  if (index < configs_.size()) {
    *configs_[index] = std::move(config);
  }
}

bool AutomationConfigStorage::remove_config(uint8_t index) {
  if (index < configs_.size()) {
    configs_.erase(configs_.begin() + index);
    return true;
  }
  return false;
}

AutomationConfig *AutomationConfigStorage::get_config(uint8_t index) {
  if (index < configs_.size()) {
    return configs_[index].get();
  }
  return nullptr;
}

void AutomationConfigStorage::sort_by_id() {
  std::sort(configs_.begin(), configs_.end(),
            [](const std::unique_ptr<AutomationConfig> &a, const std::unique_ptr<AutomationConfig> &b) {
              return a->id < b->id;
            });
}

}  // namespace esphome::automations
