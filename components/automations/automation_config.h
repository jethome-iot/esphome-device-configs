#pragma once
#include <ArduinoJson.h>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
#include "enums.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/optional.h"

namespace esphome::automations {

/// The longest string each key of a rule takes, in bytes: a longer one, or a value that is not a
/// string, is refused with the reason before anything copies it. An object id is what upstream
/// writes into its OBJECT_ID_MAX_LEN buffer, a byte for each byte of the entity's name or, for an
/// entity without one, of the device's friendly name with its MAC suffix (120 bytes and " aabbcc");
/// a thermostat's id and a preset's key are slugs of at most climate_hub's ID_MAX_LENGTH. An enum
/// word takes no more than its enum's longest word.
static constexpr size_t OBJECT_ID_MAX_BYTES = OBJECT_ID_MAX_LEN - 1;
static constexpr size_t CLIMATE_ID_MAX_BYTES = 48;

struct TriggerConfig {
  SourceTrigger source = SourceTrigger::NONE;

  union {
    struct {
      TypesInputTrigger type;
      uint32_t input_id;
    } input;

    struct {
      TypesTemperatureTrigger type;
      uint32_t sensor_id;
      float threshold;      // For Below/Above triggers
      float min_threshold;  // For Range trigger
      float max_threshold;  // For Range trigger
    } temperature;

    struct {
      TypesSwitchTrigger type;
      uint32_t switch_id;
    } switch_trigger;

    // Other
  } params;

  // Cron fields (not in union because they use std::vector)
  std::vector<uint8_t> cron_seconds;
  std::vector<uint8_t> cron_minutes;
  std::vector<uint8_t> cron_hours;
  std::vector<uint8_t> cron_days_of_month;
  std::vector<uint8_t> cron_months;
  std::vector<uint8_t> cron_days_of_week;
  optional<CronPreset> cron_preset;  // the editor's note about the form it presented, if any

  /// The six cron fields as one string, the form the file stores.
  std::string cron_string() const;

  TriggerConfig();
  ~TriggerConfig() = default;
  TriggerConfig(const TriggerConfig &other) = default;
  TriggerConfig &operator=(const TriggerConfig &other) = default;
  // Declared copies take away the implicit moves: without these a moved rule copies its condition
  // tree, and a vector that grows copies what it holds.
  TriggerConfig(TriggerConfig &&other) noexcept = default;
  TriggerConfig &operator=(TriggerConfig &&other) noexcept = default;

  void serialize(JsonObject &obj) const;
  /// `error`, when given, says why a string of it is refused; it stays empty for any other refusal.
  bool deserialize(const JsonObject &obj, std::string *error = nullptr);
};

struct ConditionConfig {
  ConditionType type = ConditionType::NONE;

  // For composite conditions (And, Or)
  std::vector<ConditionConfig> sub_conditions;

  // For Input, Switch and Temperature conditions: the entity's object id hash
  uint32_t sensor_id = 0;
  // For Input and Switch conditions
  InputConditionState state = InputConditionState::TRUE;

  // For Temperature condition
  TypesTemperatureCondition temperature_type = TypesTemperatureCondition::NONE;
  float threshold = 0.0f;      // For Below/Above conditions
  float min_threshold = 0.0f;  // For Range condition
  float max_threshold = 0.0f;  // For Range condition

  ConditionConfig();
  ~ConditionConfig() = default;
  ConditionConfig(const ConditionConfig &other) = default;
  ConditionConfig &operator=(const ConditionConfig &other) = default;
  // Declared copies take away the implicit moves: without these a moved rule copies its condition
  // tree, and a vector that grows copies what it holds.
  ConditionConfig(ConditionConfig &&other) noexcept = default;
  ConditionConfig &operator=(ConditionConfig &&other) noexcept = default;

  void serialize(JsonObject &obj) const;
  /// As TriggerConfig's, its members' strings too.
  bool deserialize(const JsonObject &obj, std::string *error = nullptr);
  bool is_valid() const { return type != ConditionType::NONE; }
};

/// One thing a climate action does to a thermostat; a follow holds one for each state.
struct ClimateStep {
  TypeClimateAction type = TypeClimateAction::NONE;
  std::string preset;  // set_preset: the preset's key
  float target = NAN;  // set_target, in °C
};

struct ClimateActionConfig {
  std::string climate;  // the thermostat's id in climate_hub, never its entity
  ClimateStep step;     // what it does; for a follow, `on` and `off` say what
  ClimateStep on;
  ClimateStep off;
};

struct ActionConfig {
  SourceAction source = SourceAction::NONE;

  union {
    struct {
      TypeSwitchAction type;
      uint32_t switch_id;
      bool invert;  // "follow" only: drive the target to the opposite of the trigger
    } switch_action;

    struct {
      uint32_t delay_ms;  // the scheduler's own unit, one below its never-run sentinel: ~49.7 days
    } delay;
  } params;

  // A climate action's, null for any other: strings, so not in the union, and apart so a switch
  // or a delay does not carry them. Never changed once read, so copies and builds share it.
  std::shared_ptr<const ClimateActionConfig> climate;

  ActionConfig();
  ~ActionConfig() = default;
  ActionConfig(const ActionConfig &other) = default;
  ActionConfig &operator=(const ActionConfig &other) = default;
  // Declared copies take away the implicit moves: without these a moved rule copies its condition
  // tree, and a vector that grows copies what it holds.
  ActionConfig(ActionConfig &&other) noexcept = default;
  ActionConfig &operator=(ActionConfig &&other) noexcept = default;

  void serialize(JsonObject &obj) const;
  /// As TriggerConfig's.
  bool deserialize(const JsonObject &obj, std::string *error = nullptr);
};

// What one rule may hold. Each list is one block of the heap, in the config and again in its build;
// at these counts a rule's blocks fit, beside its file's text, the block the boot keeps
// (automation_storage.cpp checks it for the ESP32).
static constexpr size_t MAX_TRIGGERS = 64;
static constexpr size_t MAX_ACTIONS = 128;    // in `actions`, and again in `else_actions`
static constexpr size_t MAX_CONDITIONS = 64;  // in the condition, every group and member counted
/// How deep a file reads condition groups back: the top group is two levels into the document (the
/// rule, its condition) and each group one more for its list and one for a member, and the parse
/// takes ARDUINOJSON_DEFAULT_NESTING_LIMIT levels. Only a config built in code can go deeper.
static constexpr size_t MAX_GROUP_DEPTH = (ARDUINOJSON_DEFAULT_NESTING_LIMIT - 1) / 2;

/// The values a cron trigger's six fields hold at most, a vector each: seconds 0-60, minutes,
/// hours, days of the month, months, days of the week.
static constexpr size_t CRON_VALUES_MAX = 61 + 60 + 24 + 31 + 12 + 7;

/// What make_shared takes for a climate action's config: the config and, in the same block, its
/// shared count, a pointer and two counters in libstdc++; four words leave it room.
static constexpr size_t CLIMATE_ACTION_BYTES = sizeof(ClimateActionConfig) + 4 * sizeof(void *);

struct AutomationConfig;

/// The lists a rule's document asks for, and what their elements hold, counted on it before any is
/// built.
struct RuleCounts {
  size_t triggers{0};
  size_t actions{0};
  size_t else_actions{0};
  size_t conditions{0};       // every group and member, as MAX_CONDITIONS counts them
  size_t cron_triggers{0};    // each holds its fields' values
  size_t climate_actions{0};  // in either branch, each holds a ClimateActionConfig and its count
  size_t group_depth{0};      // the deepest group, the top one 1; counted no further than one past MAX_GROUP_DEPTH

  static RuleCounts of(JsonObjectConst obj);
  /// The same of a config already built, as a lambda builds one for the engine's API: it counts the
  /// lists it holds.
  static RuleCounts of(const AutomationConfig &config);
  /// Within MAX_TRIGGERS, MAX_ACTIONS and MAX_CONDITIONS; `past_limit`, when given, otherwise says
  /// which limit it passes.
  bool within_limits(std::string *past_limit = nullptr) const;
  /// Whether its file reads back: no group deeper than MAX_GROUP_DEPTH. `why`, when given,
  /// otherwise says so.
  bool reads_back(std::string *why = nullptr) const;
  /// What the lists AutomationConfig::deserialize() builds take together, each reserved at its
  /// count: a block that holds them all holds each as it comes, short only of the few bytes the
  /// allocator adds to each. Every condition but the top one is a member of one group's list.
  size_t lists_bytes() const {
    return this->triggers * sizeof(TriggerConfig) + (this->actions + this->else_actions) * sizeof(ActionConfig) +
           (this->conditions > 0 ? this->conditions - 1 : 0) * sizeof(ConditionConfig);
  }
  /// All deserialize() takes, strings aside, each a small block no longer than its key takes and all
  /// of them within the document's text: the lists, a cron trigger's fields at their most and a
  /// climate action's config with its count. These last are small allocations of their own, which any piece of
  /// free memory takes, so they count toward what is free and not toward the block.
  size_t parse_bytes() const {
    return this->lists_bytes() + this->cron_triggers * CRON_VALUES_MAX + this->climate_actions * CLIMATE_ACTION_BYTES;
  }
};

struct AutomationConfig {
  uint32_t id{0};  // Unique ID, assigned by AutomationStorage (0 = not yet assigned)
  std::string name;
  bool enabled = true;
  AutomationMode mode = AutomationMode::SINGLE;
  std::vector<TriggerConfig> triggers;  // Multiple triggers (OR logic)
  ConditionConfig condition;            // Optional condition - check type != None
  std::vector<ActionConfig> actions;
  std::vector<ActionConfig> else_actions;  // Actions to execute when condition is false
  std::string file;                        // the file the rule sits in, set by the storage; not part of the format
  std::string build_error;  // why the rule is not built, "" when it is; set by the storage, not part of the format
  // When a run that plays an action last started, on the storage's uptime_ms() clock; unset until
  // one has since boot. Set by the storage, not part of the format.
  optional<uint64_t> last_run_ms;

  void serialize(JsonObject &obj) const;
  /// Refuses a rule past MAX_TRIGGERS, MAX_ACTIONS or MAX_CONDITIONS before building any of it, and
  /// one with a string past its key's longest, or a value there that is not a string, before
  /// copying it; `error`, when given, then says why, and stays empty for any other refusal.
  bool deserialize(const JsonObject &obj, std::string *error = nullptr);
  /// About what the config holds on the heap: itself, its strings and its vectors.
  size_t heap_bytes() const;
  /// What the config holds of its own: the same less its file name and its build error, which the
  /// engine gives it. A config about to be saved has neither yet, and the rule it replaces keeps a
  /// file of about that size.
  size_t own_heap_bytes() const;
};

/// The rules' configs in order, read as configs: each sits in a block of its own.
class ConfigList {
 public:
  using Owned = std::vector<std::unique_ptr<AutomationConfig>>;

  class const_iterator {
   public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = AutomationConfig;
    using difference_type = std::ptrdiff_t;
    using pointer = const AutomationConfig *;
    using reference = const AutomationConfig &;

    explicit const_iterator(Owned::const_iterator it) : it_(it) {}
    reference operator*() const { return **this->it_; }
    pointer operator->() const { return this->it_->get(); }
    const_iterator &operator++() {
      ++this->it_;
      return *this;
    }
    bool operator==(const const_iterator &other) const { return this->it_ == other.it_; }
    bool operator!=(const const_iterator &other) const { return this->it_ != other.it_; }

   private:
    Owned::const_iterator it_;
  };

  explicit ConfigList(const Owned &owned) : owned_(&owned) {}
  const_iterator begin() const { return const_iterator(this->owned_->begin()); }
  const_iterator end() const { return const_iterator(this->owned_->end()); }
  size_t size() const { return this->owned_->size(); }
  bool empty() const { return this->owned_->empty(); }
  const AutomationConfig &operator[](size_t index) const { return *(*this->owned_)[index]; }
  const AutomationConfig &back() const { return *this->owned_->back(); }

 private:
  const Owned *owned_;
};

class AutomationConfigStorage {
 private:
  // A block for each rule: one array of the configs themselves grew by doubling, and its step at
  // the 129th rule needed 43 KB in one piece while the old 21.5 KB were still held (#403).
  ConfigList::Owned configs_;

 public:
  // By value: a caller done with its config moves it in, and a rule is not held twice.
  void add_config(AutomationConfig config);
  AutomationConfig *get_config(uint8_t index);
  void update_config(uint8_t index, AutomationConfig config);
  bool remove_config(uint8_t index);
  ConfigList get_all_configs() const { return ConfigList(this->configs_); }
  void sort_by_id();
  void clear() { configs_.clear(); }

  size_t size() const { return configs_.size(); }
};

}  // namespace esphome::automations
