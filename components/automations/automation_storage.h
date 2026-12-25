#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "automation_config.h"
#include "esphome/components/filesystem_storage_abstract/filesystem_storage_abstract.h"
#include "esphome/components/loop_job/loop_job.h"
#include "esphome/core/component.h"
#include "esphome/core/optional.h"
#include "esphome/core/preferences.h"
#include "esphome/core/time.h"
#include "runtime_automation.h"

namespace esphome {

namespace time {
class RealTimeClock;
}

namespace automations {

enum class RunResult : uint8_t {
  STARTED,
  NOT_FOUND,
  NOT_BUILT,
  // Its mode refused: single with a run under way, parallel with every copy running.
  ALREADY_RUNNING,
  // The engine failed (its storage is not mounted), the loop task never took it, or it came
  // from inside a rule's own action.
  REFUSED,
};

/// The longest name a save takes, in characters, as for thermostats and schedules. A longer name
/// a rule had before the limit is cut to it at boot.
static constexpr size_t NAME_MAX_LENGTH = 48;
/// The rules an add stops at, those past the rule limits counted: about what the boot's floor loads
/// of rules of 350 bytes (#452). The boot takes up to 255 files, as the memory allows, so a device
/// that has more keeps them.
static constexpr size_t MAX_RULES_TO_ADD = 32;

// The rules live in internal RAM: malloc and new never reach PSRAM in this firmware. These keep the
// room the rest of the device needs; about 120 KB of rules left too little, and every boot after it
// aborted once the network came up (#403).
/// Internal RAM the boot keeps after each rule it loads, and the builds of those loaded, for the
/// services that set up after the rules: the network, the web server, the API and the update
/// check's TLS session (the figures schedules measured for its documents without PSRAM).
static constexpr size_t LOAD_HEAP_FLOOR_BYTES = 130 * 1024;
static constexpr size_t LOAD_HEAP_FLOOR_BLOCK = 40 * 1024;
/// Internal RAM a save leaves the services running beside the rules, a broker that stops reading
/// among them, as heap_() reads it.
static constexpr size_t SAVE_HEAP_KEEP_BYTES = 64 * 1024;
/// A save holds the config, the rule built from it and the document its file is written from.
static constexpr size_t SAVE_HEAP_FACTOR = 3;

/// The reason a save the heap cannot take is refused with.
extern const char *const NO_MEMORY_TO_SAVE;
/// How the reason an add or a rename is refused with while files wait on flash ends.
extern const char *const FILES_WAIT_REASON_END;
/// The reason an add or an update whose file could not be written is refused with: nothing changed.
extern const char *const NOT_WRITTEN;
/// The reason an add past MAX_RULES_TO_ADD is refused with.
extern const char *const TOO_MANY_RULES;

/// Internal RAM as heap_caps reports it.
struct HeapRoom {
  size_t free{0};
  size_t largest_block{0};
};

// Loads the rules from <storage>/<folder>/*.json, runs them, and edits them at run time.
// The mutators may be called from any task: they execute on the loop task and block the caller.
// From inside a rule's own action they refuse, the rule being driven would go away under it.
class AutomationStorage : public Component {
 public:
  AutomationStorage();

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA - 1; }

  /// Returns the assigned id, 0 on failure. The config's own id is ignored. A rule that cannot be
  /// built, an entity or a thermostat it names missing, is refused, and `error` says why. Both write
  /// the rule's file before they change the rule in memory: a write that fails (NOT_WRITTEN) leaves
  /// it as it was. An update's `persisted` is false when a rename left the old file whole, neither
  /// removed nor blanked: the rule comes back under its old name at the next boot.
  uint32_t add_automation(const AutomationConfig &config, std::string *error = nullptr);
  bool update_automation(uint32_t id, const AutomationConfig &new_config, std::string *error = nullptr,
                         bool *persisted = nullptr);
  /// The same for a config the caller is done with: moved through to the storage, never copied, so
  /// a rule of 16 KiB is held once on the way.
  uint32_t add_automation(AutomationConfig &&config, std::string *error = nullptr);
  bool update_automation(uint32_t id, AutomationConfig &&new_config, std::string *error = nullptr,
                         bool *persisted = nullptr);
  /// False when no rule carries that id. `persisted` reports whether the rule's file is gone: when
  /// it can be neither removed nor blanked, the rule comes back at the next boot.
  bool remove_automation(uint32_t id, bool *persisted = nullptr);
  /// False when no rule carries that id. `persisted` reports whether the change also reached
  /// flash: it can fail on its own, leaving the rule live but back as it was after a reboot.
  bool set_enable_automation(uint32_t id, bool enable, bool *persisted = nullptr);
  void reset_all();
  /// Plays the rule's actions now, skipping its triggers and its condition, enabled or not, as
  /// its mode allows; a rule with a condition trigger plays the branch its condition gives.
  RunResult run_automation(uint32_t id);
  /// Whether the internal heap takes a save of `config` and keeps SAVE_HEAP_KEEP_BYTES, counting
  /// what `replaced`, the rule an update replaces, frees; an update that holds no more than that
  /// rule takes no room. Any save needs a block that holds the lists its build reserves together,
  /// and one for its name. Asked before the names are compared, which copies the name twice.
  bool has_room_to_save(const AutomationConfig &config, const AutomationConfig *replaced = nullptr) const;
  /// Whether a block of the internal heap holds the lists a config of `counts` takes, together,
  /// and the heap has room for all it takes: asked before AutomationConfig::deserialize() builds
  /// it, where new would abort. Any task.
  bool has_block_to_parse(const RuleCounts &counts) const;
  /// The files the boot left on flash for lack of memory, unread, less those deleted or moved out
  /// of the folder since: none of their rules runs, and an add or a rename is refused while any
  /// waits. Loop task: it looks at the folder.
  const std::vector<std::string> &left_on_flash();
  /// The files the boot left on flash because their rule is past MAX_TRIGGERS, MAX_ACTIONS or
  /// MAX_CONDITIONS, less those deleted or moved out of the folder since: none of their rules runs,
  /// whatever the heap. They take a place among the MAX_RULES_TO_ADD and the boot's 255 and keep
  /// their file names, and hold back no add otherwise. Loop task.
  const std::vector<std::string> &past_limits();
  /// Both, in name order. Loop task.
  std::vector<std::string> not_loaded();
  /// Whether an add is refused with TOO_MANY_RULES: the rules and past_limits() make
  /// MAX_RULES_TO_ADD. Loop task.
  bool at_rule_limit();
  /// Why an add or a rename is refused while files wait on flash, "" when none does. Loop task.
  std::string files_wait_reason();
  /// Names collide by their key, the file name before it is cut to fit; `exclude_id` never
  /// blocks itself.
  bool is_name_taken(const std::string &name, uint32_t exclude_id = 0) const;
  /// A name is UTF-8 text of at most NAME_MAX_LENGTH characters without control characters;
  /// `error` says which rule it breaks. An update keeps a name the rule already has, whatever it
  /// is, unless it is longer than that.
  static bool check_name(std::string_view name, std::string *error = nullptr);
  /// Whether `name` is at most NAME_MAX_LENGTH characters; `error` says it is not.
  static bool name_fits(std::string_view name, std::string *error = nullptr);
  /// `name` cut to what name_fits() takes: whole characters up to NAME_MAX_LENGTH, and a name that
  /// is not UTF-8, past its bytes' limit, at that many bytes. As it is when it fits.
  static std::string fit_name(const std::string &name);
  /// The names of the rules whose trigger or condition names the binary sensor `key` (its object
  /// id's fnv1 hash), built or not: one that found no such input still names it. Loop task, as
  /// configs().
  std::vector<std::string> rules_naming_binary_sensor(uint32_t key) const;
  /// The binary sensor `key` came or went, as a virtual input does: the rules that name it are
  /// built or dropped to match, as a thermostat's are. Loop task.
  void rebuild_rules_naming_binary_sensor(uint32_t key);
  /// Whether a run of that rule is under way. For the loop task, as configs() is.
  bool is_running(uint32_t id) const;
  /// The clock of AutomationConfig::last_run_ms: milliseconds since boot, never wrapping.
  /// Virtual so the unit tests can move it.
  virtual uint64_t uptime_ms() const;
  // A run of rule `id` has started: RuntimeAutomation stamps its config.
  void note_run_(uint32_t id);

  /// The loaded configs. They belong to the loop task, which the mutators above and a rule's
  /// own dispatch run on: a caller on another task reads them through run_on_loop().
  const AutomationConfigStorage &configs() const { return this->config_storage_; }

  /// Runs @p job on the loop task and blocks until it answers, for a reader that is not the
  /// loop — an ESP-IDF HTTP handler runs on the server's task. False when the loop never got
  /// to it, and then the job did not run and never will.
  /// Virtual so the unit tests, which have one task, can count what crosses and refuse it.
  virtual bool run_on_loop(std::function<bool()> &&job);

  void set_time_source(time::RealTimeClock *rtc) { this->rtc_ = rtc; }
  void set_preference_hash(uint32_t hash) { this->preference_hash_ = hash; }
  void set_folder_path(const std::string &path) { this->folder_path_ = path; }
  void set_storage(filesystem_storage_abstract::FilesystemStorageAbstract *storage) {
    this->storage_backend_ = storage;
  }

  bool has_rtc() const { return this->rtc_ != nullptr; }
  // Virtual so the unit tests can hold a delay, fire it themselves and move the clock.
  virtual void schedule_delay(uint32_t id, uint32_t delay_ms, std::function<void()> &&f) {
    this->set_timeout(id, delay_ms, std::move(f));
  }
  virtual void cancel_delay(uint32_t id) { this->cancel_timeout(id); }
  virtual uint32_t now_ms() const;
  // Runs a rule's own step, so an edit from inside it is refused as from any other dispatch.
  template<typename F> void drive(RuntimeAutomation &rule, F &&step) {
    this->driving_.push_back(&rule);
    step();
    this->driving_.pop_back();
  }

  template<typename E> struct Subscription {
    AutomationStorage *engine;
    E *entity;
    // The next state is a level, not an edge (expect_level()).
    bool level_only{false};
    // Also told the states the plain callback leaves out (watch_every_state_()).
    bool every_state{false};
  };
  // The next state from this input is a level, not an edge: a flipped inversion re-emits the
  // sensor's state, which conditions may read but press, release, change and click must not act
  // on. Only an input a rule subscribed to takes the mark.
  void expect_level(binary_sensor::BinarySensor *entity);
  void dispatch_binary_sensor_(binary_sensor::BinarySensor *entity, bool state, bool level = false);
  void dispatch_switch_(switch_::Switch *entity, bool state);
  void dispatch_sensor_(sensor::Sensor *entity, float value);

 protected:
  // Internal RAM that new and std::string draw on. A seam: the tests stand in a heap that runs short.
  virtual HeapRoom heap_() const;
  // Before a file is read and after: the floor above what the rules loaded so far will build.
  // `seen`, when given, is the heap the check read.
  bool has_room_to_load_(size_t to_build, HeapRoom *seen = nullptr) const;
  // A file left after an earlier one was; one whose parse ran out, with the heap as it ran out; one
  // the floor refused, with the heap the check read and the builds still to come, which the log
  // adds to the floor as its need.
  void leave_on_flash_(const std::string &filename);
  void leave_on_flash_(const std::string &filename, const HeapRoom &seen);
  void leave_on_flash_(const std::string &filename, const HeapRoom &seen, size_t to_build);
  // Drops from both lists of files not loaded those no longer in the folder.
  void prune_not_loaded_();
  // Both take the config out of what they are given once its checks pass.
  uint32_t add_automation_(AutomationConfig &config, std::string *error);
  bool update_automation_(uint32_t id, AutomationConfig &new_config, std::string *error, bool *persisted);
  bool remove_automation_(uint32_t id, bool *persisted);
  bool set_enable_automation_(uint32_t id, bool enable, bool *persisted);
  void reset_all_();
  RunResult run_automation_(uint32_t id);
  bool run_on_loop_(std::function<bool()> &&job);

  void subscribe_(const RuntimeAutomation &automation);
  void subscribe_(const CompiledCondition &condition);
  void subscribe_to_(binary_sensor::BinarySensor *entity);
  void subscribe_to_(switch_::Switch *entity);
  void subscribe_to_(sensor::Sensor *entity);
  void watch_every_state_(binary_sensor::BinarySensor *entity);
  void recheck_conditions_();
  /// The startup event, every component set up.
  void startup_();
  /// A condition trigger starts watching once the startup event has passed; before it, that
  /// event starts it.
  void start_watching_(RuntimeAutomation &rule);
  void on_released_(switch_::Switch *sw);
  /// climate_hub created, removed or re-keyed the presets of a thermostat: the rules that name
  /// it are built or dropped to match.
  void on_climate_change_(const std::string &climate_id);
  /// Builds or drops, to match, each rule `names` picks; `what` is what came back, for the log.
  void rebuild_rules_(std::function<bool(const AutomationConfig &)> names, std::string what);
  template<typename F> void each_rule_(F call);
  bool too_deep_();
  void check_time_();
  void dispatch_time_(const ESPTime &time, CronTriggers which);
  void cross_dst_(ESPTime last, int64_t last_local, const ESPTime &now, int64_t now_local);
  // A DST hold as it outlives a restart: the local second it holds to, and the UTC moment the
  // local clock passes it, after which the record means nothing.
  struct StoredHold {
    int64_t held_until;
    int64_t expires;
  };
  void restore_hold_();
  void store_hold_(const StoredHold &hold);
  void drop_hold_();
  virtual ESPTime clock_now_();

  std::string name_key_(const std::string &name) const;
  std::string get_folder_path_() const;
  std::string filename_for_(const std::string &name, uint32_t id) const;
  uint32_t allocate_id_();
  bool ensure_directory_exists_(const std::string &path);
  // Why a file read holds no rule: one the loader refuses, or one it leaves on flash and counts.
  enum class NotLoaded : uint8_t { REFUSED, NO_MEMORY, PAST_LIMITS };
  // `why` says which: a parse that ran out of heap leaves the file for a later boot, a rule past
  // the limits for its author. `ran_out`, when given, is the heap as that parse ran out.
  bool load_automation_from_file_(const std::string &filepath, NotLoaded *why = nullptr, HeapRoom *ran_out = nullptr);
  // Whether the config's file fits MAX_FILE_BYTES; `cut_short` says the heap could not hold its
  // document, which no measure of what is left can tell.
  bool fits_a_file_(const AutomationConfig &config, bool *cut_short) const;
  bool save_automation_to_file_(const AutomationConfig &config);
  // Whether the file is gone, or blank so the loader refuses it: either way the rule stays deleted.
  bool delete_file_(const std::string &filename);
  // The documents a file is read, measured and written from. A seam: the tests stand in one that
  // runs out.
  virtual ArduinoJson::Allocator *json_allocator_() const;
  // Seam: no host filesystem lets a test refuse one file, and that is the case worth testing.
  virtual bool remove_file_(const std::string &filepath);
  std::vector<bool> resolve_duplicates_();
  void normalize_filenames_(const std::vector<bool> &changed);
  int find_automation_index_by_id_(uint32_t id) const;

  void print_trigger_info_(const TriggerConfig &trigger, int indent);
  void print_condition_info_(const ConditionConfig &condition, int indent);
  void print_action_info_(const ActionConfig &action, int indent);

  // Index-aligned with config_storage_; a config that failed to build keeps a nullptr slot.
  std::vector<std::unique_ptr<RuntimeAutomation>> automations_;
  AutomationConfigStorage config_storage_;
  std::vector<std::string> left_on_flash_;
  std::vector<std::string> past_limits_;
  uint32_t next_id_{1};
  time::RealTimeClock *rtc_{nullptr};
  optional<ESPTime> last_check_;
  // Set when the clocks went back for DST: the local second up to which rules at given hours
  // have already run, so the repeated hour does not run them again.
  optional<int64_t> held_until_;
  // Read at boot, for the first tick with a valid time to take up.
  optional<StoredHold> stored_hold_;
  ESPPreferenceObject hold_pref_;
  // The record on flash still holds something.
  bool hold_stored_{false};
  uint32_t preference_hash_{0};
  loop_job::LoopDispatcher dispatcher_;
  // The rules being driven, innermost last. An edit while any is would pull it from under it,
  // and how many there are is how deeply dispatches nest, which too_deep_() bounds.
  std::vector<RuntimeAutomation *> driving_;
  // The startup event has been dispatched: every component has set up, so a condition reads
  // the states the device boots with.
  bool started_{false};

  // One subscription per entity, kept for the life of the device.
  std::vector<std::unique_ptr<Subscription<binary_sensor::BinarySensor>>> binary_sensor_subs_;
  std::vector<std::unique_ptr<Subscription<switch_::Switch>>> switch_subs_;
  std::vector<std::unique_ptr<Subscription<sensor::Sensor>>> sensor_subs_;

  filesystem_storage_abstract::FilesystemStorageAbstract *storage_backend_{nullptr};
  std::string folder_path_{"automations"};
};

}  // namespace automations

extern automations::AutomationStorage *global_automation_storage;  // NOLINT

}  // namespace esphome
