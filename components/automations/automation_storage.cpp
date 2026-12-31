#include "automation_storage.h"
#include <ArduinoJson.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <iterator>
#include <sys/stat.h>
#include "esphome/components/case_fold/case_fold.h"
#include "esphome/components/switch_hold/switch_hold.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_CLIMATE_HUB
#include "esphome/components/climate_hub/climate_hub.h"
#endif
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif

namespace esphome {

automations::AutomationStorage *global_automation_storage = nullptr;  // NOLINT

namespace automations {

static const char *const TAG = "automations";

const char *const NO_MEMORY_TO_SAVE = "Not enough free memory on the device to save this rule";
const char *const FILES_WAIT_REASON_END = ", or make room and restart, before adding or renaming a rule";
const char *const NOT_WRITTEN = "The automation's file could not be written";
const char *const TOO_MANY_RULES = "This device allows 32 automations; delete one to add another";
static_assert(MAX_RULES_TO_ADD == 32, "the sentence above names the limit");

// The rules the boot loads at most: AutomationConfigStorage indexes by uint8_t. An add stops at
// MAX_RULES_TO_ADD.
static const uint32_t MAX_AUTOMATIONS = 255;
// LittleFS refuses names longer than CONFIG_LITTLEFS_OBJ_NAME_LEN (64).
static const size_t MAX_FILENAME_BYTES = 48;
// The loader refuses anything larger, so nothing larger may ever be written.
static const size_t MAX_FILE_BYTES = 16384;
// A cron tick further away than this from the previous one is a clock jump, not elapsed time.
static const time_t MAX_TIMESTAMP_DRIFT = 900;
// A local offset that moves by more than the drift and at most this, while time runs on, is a
// DST switch; a larger move is a new zone and is taken as a jump.
static const int64_t MAX_DST_SHIFT = 3600;
// A switch an action drives calls back in synchronously: rules that trigger each other would
// otherwise recurse until the loop task's stack runs out. Eight levels fit it as
// boards/jxd-cpu-e1eth.yaml sizes it, an /events state event at the deepest included (#345).
static const uint8_t MAX_DISPATCH_DEPTH = 8;

// Cut to at most `limit` bytes without splitting a UTF-8 character.
static std::string truncate_utf8(const std::string &text, size_t limit) {
  size_t cut = 0;
  for (size_t i = 0; i < text.size();) {
    auto lead = static_cast<unsigned char>(text[i]);
    size_t width = 1;
    if ((lead & 0xE0) == 0xC0) {
      width = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      width = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      width = 4;
    }
    if (i + width > limit)
      break;
    i += width;
    cut = i;
  }
  return text.substr(0, cut);
}

// How many file names the boot holds at once: a folder of thousands is read a batch at a time.
static const size_t FILENAMES_PER_BATCH = MAX_AUTOMATIONS;

// What a read of the folder came to.
enum class FolderRead : uint8_t { WHOLE, CUT_SHORT, UNREADABLE };

// Into `batch`, in name order, the first `count` names of the folder's .json files that sort after
// `after`, every name when it is empty: the folder is read once for each batch, and only the batch
// is held. A read that fails midway keeps the names it reached.
static FolderRead next_filenames(const std::string &folder_path, const std::string &after, size_t count,
                                 std::vector<std::string> &batch) {
  batch.clear();
  DIR *dir = opendir(folder_path.c_str());
  if (dir == nullptr)
    return FolderRead::UNREADABLE;
  // readdir ends on an error as at the end: only errno tells them apart.
  errno = 0;
  while (struct dirent *entry = readdir(dir)) {
    const char *name = entry->d_name;
    const size_t length = strlen(name);
    if (length <= 5 || strcmp(name + length - 5, ".json") != 0)
      continue;
    if (!after.empty() && after.compare(name) >= 0)
      continue;
    if (batch.size() == count && batch.back().compare(name) <= 0)
      continue;
    batch.insert(std::upper_bound(batch.begin(), batch.end(), name,
                                  [](const char *key, const std::string &kept) { return kept.compare(key) > 0; }),
                 std::string(name));
    if (batch.size() > count)
      batch.pop_back();
  }
  const bool whole = errno == 0;
  closedir(dir);
  return whole ? FolderRead::WHOLE : FolderRead::CUT_SHORT;
}

static bool file_exists(const std::string &path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

AutomationStorage::AutomationStorage() { global_automation_storage = this; }

uint32_t AutomationStorage::now_ms() const { return millis(); }

uint64_t AutomationStorage::uptime_ms() const { return millis_64(); }

ESPTime AutomationStorage::clock_now_() { return this->rtc_->now(); }

// --- Setup and runtime ---

// Drives every built rule in turn.
template<typename F> void AutomationStorage::each_rule_(F call) {
  for (size_t i = 0; i < this->automations_.size(); i++) {
    RuntimeAutomation *rule = this->automations_[i].get();
    if (rule != nullptr)
      this->drive(*rule, [&]() { call(*rule); });
  }
}

bool AutomationStorage::too_deep_() {
  if (this->driving_.size() < MAX_DISPATCH_DEPTH)
    return false;
  ESP_LOGW(TAG, "Automation '%s': events nested %u deep, dropping the next; do rules trigger each other in a loop?",
           this->driving_.back()->get_name().c_str(), static_cast<unsigned>(this->driving_.size()));
  // The rules being driven remember a result from before the event dropped here: the next event
  // they see, however unrelated, would set the loop off again.
  for (RuntimeAutomation *rule : this->driving_)
    rule->resync_condition();
  return true;
}

void AutomationStorage::setup() {
  this->dispatcher_.capture_loop_task();
  if (this->storage_backend_ == nullptr || !this->storage_backend_->is_mounted()) {
    ESP_LOGE(TAG, "Storage not mounted");
    this->mark_failed();
    return;
  }

  std::string folder_path = this->get_folder_path_();
  if (!this->ensure_directory_exists_(folder_path)) {
    ESP_LOGE(TAG, "Cannot create '%s'", folder_path.c_str());
    this->mark_failed();
    return;
  }

  {
    // readdir's order is the filesystem's; which rules a short heap leaves out should not be.
    std::vector<std::string> filenames;
    FolderRead read = next_filenames(folder_path, "", FILENAMES_PER_BATCH, filenames);
    if (read == FolderRead::UNREADABLE) {
      ESP_LOGE(TAG, "Cannot read '%s'", folder_path.c_str());
      this->mark_failed();
      return;
    }
    // What the rules loaded so far take once built, after this loop: the floor is kept above it too.
    size_t to_build = 0;
    bool full = false;
    while (!full) {
      // It may have missed names that sort before those it kept: they load, and the reading stops.
      if (read == FolderRead::CUT_SHORT)
        ESP_LOGE(TAG, "Reading '%s' failed midway: the files it did not reach are not loaded", folder_path.c_str());
      for (const std::string &filename : filenames) {
        if (this->config_storage_.size() + this->left_on_flash_.size() + this->past_limits_.size() >= MAX_AUTOMATIONS) {
          ESP_LOGE(TAG, "More than %u automations in '%s'; ignoring '%s' and any after it",
                   static_cast<unsigned>(MAX_AUTOMATIONS), folder_path.c_str(), filename.c_str());
          full = true;
          break;
        }
        // setup() runs before the loop feeds the watchdog.
        App.feed_wdt();
        const std::string path = folder_path + "/" + filename;
        // A file stat cannot read goes on to the load, which says why.
        struct stat st;
        const bool sized = stat(path.c_str(), &st) == 0;
        const size_t bytes = sized ? static_cast<size_t>(st.st_size) : 0;
        // A file empty or over the ceiling is refused whole without being read, so it costs the heap
        // nothing, holds back none of the files after it, and is no rule left for lack of memory.
        if (sized && (bytes == 0 || bytes > MAX_FILE_BYTES)) {
          this->load_automation_from_file_(path);
          continue;
        }
        // Once the heap ran short the rest stay on flash too, so which rules run does not depend on their size.
        if (!this->left_on_flash_.empty()) {
          this->leave_on_flash_(filename);
          continue;
        }
        HeapRoom seen;
        if (!this->has_room_to_load_(to_build, &seen)) {
          this->leave_on_flash_(filename, seen, to_build);
          continue;
        }
        NotLoaded why = NotLoaded::REFUSED;
        if (!this->load_automation_from_file_(path, &why, &seen)) {
          // The parse ran out past the floor's check, so its line has no floor to weigh against.
          if (why == NotLoaded::NO_MEMORY)
            this->leave_on_flash_(filename, seen);
          // No heap loads it, so it holds back none of the files after it.
          if (why == NotLoaded::PAST_LIMITS)
            this->past_limits_.push_back(filename);
          continue;
        }
        // What the rule keeps, its file's text and parse gone, and what its build will hold. The
        // config's heap_bytes() stands for the build, which takes less: about 300 bytes for a rule
        // whose config takes 515, so the floor holds a little more than it says.
        const size_t built = this->config_storage_.get_all_configs().back().heap_bytes();
        if (!this->has_room_to_load_(to_build + built, &seen)) {
          this->config_storage_.remove_config(static_cast<uint8_t>(this->config_storage_.size() - 1));
          this->leave_on_flash_(filename, seen, to_build + built);
          continue;
        }
        to_build += built;
      }
      if (full || read != FolderRead::WHOLE || filenames.size() < FILENAMES_PER_BATCH)
        break;
      const std::string after = filenames.back();
      read = next_filenames(folder_path, after, FILENAMES_PER_BATCH, filenames);
      if (read == FolderRead::UNREADABLE) {
        ESP_LOGE(TAG, "Cannot read '%s' past '%s': the files after it are not loaded", folder_path.c_str(),
                 after.c_str());
        break;
      }
    }
  }

  this->normalize_filenames_(this->resolve_duplicates_());
  this->config_storage_.sort_by_id();

  for (size_t i = 0; i < this->config_storage_.size(); i++) {
    AutomationConfig *config = this->config_storage_.get_config(static_cast<uint8_t>(i));
    auto automation = RuntimeAutomation::build(this, *config, &config->build_error);
    if (automation != nullptr)
      this->subscribe_(*automation);
    this->automations_.push_back(std::move(automation));
  }
  ESP_LOGD(TAG, "Loaded %u automations from '%s' (next_id: %u)", static_cast<unsigned>(this->config_storage_.size()),
           folder_path.c_str(), static_cast<unsigned>(this->next_id_));
#ifdef USE_CLIMATE_HUB
  // The hub sets up first, so its thermostats were there for the builds above.
  if (global_climate_hub != nullptr)
    global_climate_hub->add_on_change_callback([this](const std::string &id) { this->on_climate_change_(id); });
#endif

  if (this->rtc_ != nullptr) {
    this->restore_hold_();
    this->set_interval(1000, [this]() { this->check_time_(); });
  } else {
    ESP_LOGW(TAG, "No time source: cron triggers are disabled");
  }
  // A thermostat that lets a relay go hands it back to the rules that follow a condition.
  switch_hold::add_on_release_callback([this](switch_::Switch *sw) { this->on_released_(sw); });
  // Once every component has finished setting up.
  this->defer([this]() { this->startup_(); });
}

// Startup triggers fire, and condition triggers start watching.
void AutomationStorage::startup_() {
  this->started_ = true;
  this->each_rule_([](RuntimeAutomation &rule) { rule.on_startup(); });
}

template<typename E, typename F>
static void ensure_subscription(std::vector<std::unique_ptr<AutomationStorage::Subscription<E>>> &subs,
                                AutomationStorage *engine, E *entity, F attach) {
  for (const auto &sub : subs) {
    if (sub->entity == entity)
      return;
  }
  auto sub = std::make_unique<AutomationStorage::Subscription<E>>();
  sub->engine = engine;
  sub->entity = entity;
  attach(sub.get());
  subs.push_back(std::move(sub));
}

void AutomationStorage::subscribe_(const RuntimeAutomation &automation) {
  for (const auto &trigger : automation.get_triggers()) {
    switch (trigger.source) {
      case SourceTrigger::INPUT:
        this->subscribe_to_(trigger.binary_sensor);
        break;
      case SourceTrigger::SWITCH:
        this->subscribe_to_(trigger.sw);
        break;
      case SourceTrigger::TEMPERATURE:
        this->subscribe_to_(trigger.sensor);
        break;
      case SourceTrigger::CONDITION:
        // build() refuses a condition trigger without a condition.
        this->subscribe_(*automation.get_condition());
        break;
      default:
        break;
    }
  }
}

// Every entity the condition reads, so a change to any of them reaches the rule.
void AutomationStorage::subscribe_(const CompiledCondition &condition) {
  switch (condition.type) {
    case ConditionType::INPUT:
      this->subscribe_to_(condition.binary_sensor);
      this->watch_every_state_(condition.binary_sensor);
      break;
    case ConditionType::SWITCH:
      this->subscribe_to_(condition.sw);
      break;
    case ConditionType::TEMPERATURE:
      this->subscribe_to_(condition.sensor);
      break;
    case ConditionType::AND:
    case ConditionType::OR:
    case ConditionType::XOR:
      for (const auto &sub : condition.subs)
        this->subscribe_(sub);
      break;
    default:
      break;
  }
}

void AutomationStorage::subscribe_to_(binary_sensor::BinarySensor *entity) {
#ifdef USE_BINARY_SENSOR
  ensure_subscription(this->binary_sensor_subs_, this, entity, [](Subscription<binary_sensor::BinarySensor> *sub) {
    sub->entity->add_on_state_callback([sub](bool state) {
      const bool level = sub->level_only;
      sub->level_only = false;
      sub->engine->dispatch_binary_sensor_(sub->entity, state, level);
    });
  });
#endif
}

// The plain callback leaves out an input's first state when it does not trigger on it, and every
// loss of state; a condition reads both.
void AutomationStorage::watch_every_state_(binary_sensor::BinarySensor *entity) {
#ifdef USE_BINARY_SENSOR
  for (const auto &sub : this->binary_sensor_subs_) {
    if (sub->entity != entity || sub->every_state)
      continue;
    sub->every_state = true;
    entity->add_full_state_callback([this, entity](optional<bool> previous, optional<bool> current) {
      // A change from one state to another comes through the plain callback. An input that is gone,
      // a deleted virtual input made internal first, did not turn off: its owner rebuilds the rules
      // that name it, which stops them.
      if ((!previous.has_value() || !current.has_value()) && !entity->is_internal())
        this->recheck_conditions_();
    });
  }
#endif
}

void AutomationStorage::subscribe_to_(switch_::Switch *entity) {
#ifdef USE_SWITCH
  ensure_subscription(this->switch_subs_, this, entity, [](Subscription<switch_::Switch> *sub) {
    sub->entity->add_on_state_callback([sub](bool state) { sub->engine->dispatch_switch_(sub->entity, state); });
  });
#endif
}

void AutomationStorage::subscribe_to_(sensor::Sensor *entity) {
#ifdef USE_SENSOR
  ensure_subscription(this->sensor_subs_, this, entity, [](Subscription<sensor::Sensor> *sub) {
    sub->entity->add_on_state_callback([sub](float value) { sub->engine->dispatch_sensor_(sub->entity, value); });
  });
#endif
}

void AutomationStorage::start_watching_(RuntimeAutomation &rule) {
  if (this->started_ && rule.watches_condition())
    this->drive(rule, [&rule]() { rule.watch_condition(); });
}

void AutomationStorage::on_climate_change_(const std::string &climate_id) {
  this->rebuild_rules_([climate_id](const AutomationConfig &config) { return names_climate(config, climate_id); },
                       "thermostat '" + climate_id + "'");
}

// A built rule that still builds is left running; only the ones whose state changes move.
void AutomationStorage::rebuild_rules_(std::function<bool(const AutomationConfig &)> names, std::string what) {
  // A lambda behind a rule's own switch action may have made the change: rebuilding now would
  // pull that rule from under its run.
  if (!this->driving_.empty()) {
    this->defer([this, names = std::move(names), what = std::move(what)]() { this->rebuild_rules_(names, what); });
    return;
  }
  for (size_t i = 0; i < this->config_storage_.size(); i++) {
    AutomationConfig *config = this->config_storage_.get_config(static_cast<uint8_t>(i));
    if (!names(*config))
      continue;
    std::string error;
    auto rebuilt = RuntimeAutomation::build(this, *config, &error);
    const bool built = this->automations_[i] != nullptr;
    if (rebuilt == nullptr) {
      config->build_error = error;
      if (built) {
        ESP_LOGW(TAG, "Automation '%s' is not built any more: %s", config->name.c_str(), error.c_str());
        this->automations_[i].reset();
      }
    } else if (!built) {
      ESP_LOGI(TAG, "Automation '%s' is built: %s is there", config->name.c_str(), what.c_str());
      config->build_error.clear();
      this->subscribe_(*rebuilt);
      this->automations_[i] = std::move(rebuilt);
      this->start_watching_(*this->automations_[i]);
    }
  }
}

void AutomationStorage::expect_level(binary_sensor::BinarySensor *entity) {
  for (const auto &sub : this->binary_sensor_subs_) {
    if (sub->entity == entity)
      sub->level_only = true;
  }
}

void AutomationStorage::dispatch_binary_sensor_(binary_sensor::BinarySensor *entity, bool state, bool level) {
  if (!this->too_deep_())
    this->each_rule_([=](RuntimeAutomation &rule) { rule.on_binary_sensor(entity, state, level); });
}

void AutomationStorage::dispatch_switch_(switch_::Switch *entity, bool state) {
  if (!this->too_deep_())
    this->each_rule_([=](RuntimeAutomation &rule) { rule.on_switch(entity, state); });
}

void AutomationStorage::dispatch_sensor_(sensor::Sensor *entity, float value) {
  if (!this->too_deep_())
    this->each_rule_([=](RuntimeAutomation &rule) { rule.on_sensor(entity, value); });
}

void AutomationStorage::recheck_conditions_() {
  if (!this->too_deep_())
    this->each_rule_([](RuntimeAutomation &rule) { rule.recheck_condition(); });
}

void AutomationStorage::on_released_(switch_::Switch *sw) {
  if (!this->too_deep_())
    this->each_rule_([sw](RuntimeAutomation &rule) { rule.on_released(sw); });
}

// The local clock in seconds, read from the fields: a DST switch moves it, not the timestamp.
static int64_t local_seconds(const ESPTime &time) {
  ESPTime copy = time;
  copy.recalc_timestamp_utc(false);
  return copy.timestamp;
}

void AutomationStorage::dispatch_time_(const ESPTime &time, CronTriggers which) {
  this->each_rule_([&time, which](RuntimeAutomation &rule) { rule.on_time(time, which); });
}

// Same catch-up and clock-jump handling as the core cron trigger, for all rules at once, except
// across a DST switch, which the core trigger takes for an ordinary second.
void AutomationStorage::check_time_() {
  ESPTime now = this->clock_now_();
  if (!now.is_valid())
    return;
  const int64_t now_local = local_seconds(now);
  if (!this->last_check_.has_value() && this->stored_hold_.has_value()) {
    // held_until is a reading in the offset the record was written in; another zone's clock
    // never read it.
    const StoredHold &hold = *this->stored_hold_;
    if (now.timestamp < hold.expires && now_local - now.timestamp == hold.held_until + 1 - hold.expires)
      this->held_until_ = hold.held_until;
    this->stored_hold_.reset();
  }
  auto fire = [this](const ESPTime &time, int64_t local) {
    if (this->held_until_.has_value() && local <= *this->held_until_) {
      this->dispatch_time_(time, CronTriggers::EVERY_HOUR);
      return;
    }
    this->held_until_.reset();
    this->dispatch_time_(time, CronTriggers::ALL);
  };
  if (this->last_check_.has_value()) {
    ESPTime &last = *this->last_check_;
    int64_t local = local_seconds(last);
    const int64_t elapsed = now.timestamp - last.timestamp;
    const int64_t shift = now_local - local - elapsed;
    const int64_t moved = shift < 0 ? -shift : shift;
    if (elapsed > 0 && elapsed <= MAX_TIMESTAMP_DRIFT && moved > MAX_TIMESTAMP_DRIFT && moved <= MAX_DST_SHIFT) {
      this->cross_dst_(last, local, now, now_local);
      this->last_check_ = now;
      return;
    }
    if (shift != 0)
      this->drop_hold_();
    if (last > now && last.timestamp - now.timestamp > MAX_TIMESTAMP_DRIFT) {
      ESP_LOGW(TAG, "Time has jumped back");
      this->drop_hold_();
    } else if (last >= now) {
      return;
    } else if (elapsed > MAX_TIMESTAMP_DRIFT) {
      ESP_LOGW(TAG, "Time has jumped ahead");
      this->last_check_ = now;
      return;
    }
    while (true) {
      last.increment_second();
      local++;
      if (last >= now)
        break;
      fire(last, local);
    }
  }
  this->last_check_ = now;
  fire(now, now_local);
}

static bool runs_at_hours(const RuntimeAutomation &rule) {
  for (const auto &trigger : rule.get_triggers()) {
    if (trigger.source == SourceTrigger::CRON && !trigger.every_hour())
      return true;
  }
  return false;
}

// A rule that runs every hour keeps to the seconds that passed. One at given hours follows the
// local clock: forward, it runs once for the times skipped; back, not again for the repeated ones.
void AutomationStorage::cross_dst_(ESPTime last, int64_t last_local, const ESPTime &now, int64_t now_local) {
  const bool forward = now_local > last_local;
  ESP_LOGI(TAG, "Clocks went %s for DST", forward ? "forward" : "back");
  if (forward) {
    // Seconds a hold still covers ran before the clocks went back.
    const int64_t ran = std::max(last_local, this->held_until_.value_or(last_local));
    std::vector<bool> done(this->automations_.size());
    for (size_t i = 0; i < this->automations_.size(); i++)
      done[i] = this->automations_[i] == nullptr || !runs_at_hours(*this->automations_[i]);
    ESPTime wall = last;
    for (int64_t s = last_local + 1; s < now_local; s++) {
      wall.increment_second();
      if (s <= ran)
        continue;
      for (size_t i = 0; i < this->automations_.size(); i++) {
        if (done[i])
          continue;
        RuntimeAutomation &rule = *this->automations_[i];
        this->drive(rule, [&]() { done[i] = rule.on_time(wall, CronTriggers::AT_HOURS); });
      }
    }
    if (now_local > ran)
      this->held_until_.reset();
  } else {
    const int64_t held = std::max(this->held_until_.value_or(last_local), last_local);
    this->held_until_ = held;
    this->store_hold_({held, now.timestamp + held - now_local + 1});
  }
  while (true) {
    last.increment_second();
    if (last >= now)
      break;
    this->dispatch_time_(last, CronTriggers::EVERY_HOUR);
  }
  this->dispatch_time_(now, this->held_until_.has_value() ? CronTriggers::EVERY_HOUR : CronTriggers::ALL);
}

void AutomationStorage::restore_hold_() {
  this->hold_pref_ = global_preferences->make_preference<StoredHold>(this->preference_hash_, true);
  StoredHold hold{};
  this->hold_stored_ = this->hold_pref_.load(&hold) && hold.expires != 0;
  if (this->hold_stored_)
    this->stored_hold_ = hold;
}

// save() only queues the record on ESP32: sync() is what reaches NVS, and a restart soon after
// the switch is what the record is for.
void AutomationStorage::store_hold_(const StoredHold &hold) {
  this->hold_stored_ = hold.expires != 0;
  if (!this->hold_pref_.save(&hold) || !global_preferences->sync())
    ESP_LOGW(TAG, "Cannot store the DST hold: a restart in the repeated hour runs its rules again");
}

// A jump or a new zone ends the hold: its record, even one whose hold already ran out, must
// not bring it back after a restart.
void AutomationStorage::drop_hold_() {
  this->held_until_.reset();
  if (this->hold_stored_)
    this->store_hold_({0, 0});
}

// --- Mutators: any task in, loop task does the work ---

static_assert(NAME_MAX_LENGTH == 48, "the sentence below names the limit");
static const char *const NAME_TOO_LONG = "Name is longer than 48 characters";

static bool name_refused(std::string *error, const char *why) {
  if (error != nullptr)
    *error = why;
  return false;
}

bool AutomationStorage::check_name(std::string_view name, std::string *error) {
  size_t chars;
  bool control;
  if (!case_fold::count_chars(name, &chars, &control))
    return name_refused(error, "Name is not valid UTF-8");
  if (chars > NAME_MAX_LENGTH)
    return name_refused(error, NAME_TOO_LONG);
  if (control)
    return name_refused(error, "Name cannot contain control characters");
  return true;
}

bool AutomationStorage::name_fits(std::string_view name, std::string *error) {
  // No character is more than four bytes, so past that many the name is too long whatever it
  // holds. A name that is not UTF-8 is check_name()'s to refuse; up to where it breaks it counts.
  if (name.size() > 4 * NAME_MAX_LENGTH)
    return name_refused(error, NAME_TOO_LONG);
  size_t chars = 0;
  bool control;
  case_fold::count_chars(name, &chars, &control);
  return chars <= NAME_MAX_LENGTH || name_refused(error, NAME_TOO_LONG);
}

std::string AutomationStorage::fit_name(const std::string &name) {
  size_t chars = 0;
  bool control;
  case_fold::count_chars(name, &chars, &control);
  // Whole characters, all of them before any byte that is not UTF-8.
  if (chars > NAME_MAX_LENGTH)
    return case_fold::cut_chars(name, NAME_MAX_LENGTH);
  // Only a name that breaks within its first NAME_MAX_LENGTH characters is still too long here.
  if (name.size() > 4 * NAME_MAX_LENGTH)
    return name.substr(0, 4 * NAME_MAX_LENGTH);
  return name;
}

bool AutomationStorage::run_on_loop(std::function<bool()> &&job) {
  // A failed component is not scheduled, so a deferred job would only wait out the timeout.
  // Its mutators refuse for that same reason, so nothing can move the list under a reader
  // that runs where it stands.
  if (this->is_failed())
    return job();
  return this->dispatcher_.run_on_loop(this, std::move(job));
}

bool AutomationStorage::run_on_loop_(std::function<bool()> &&job) {
  // The scheduler drops deferred items of a failed component, so a cross-task call would wait
  // out the dispatcher's timeout and an inline one would edit state that never reaches flash.
  if (this->is_failed()) {
    ESP_LOGE(TAG, "Automation storage is not available");
    return false;
  }
  if (this->dispatcher_.on_loop_task()) {
    if (!this->driving_.empty()) {
      ESP_LOGE(TAG, "Rules cannot be edited from inside a rule's own action");
      return false;
    }
    return job();
  }
  return this->dispatcher_.run_on_loop(this, std::move(job));
}

uint32_t AutomationStorage::add_automation(const AutomationConfig &config, std::string *error) {
  return this->add_automation(AutomationConfig(config), error);
}

uint32_t AutomationStorage::add_automation(AutomationConfig &&config, std::string *error) {
  auto copy = std::make_shared<AutomationConfig>(std::move(config));
  auto assigned = std::make_shared<uint32_t>(0);
  // Shared, like the copy: a job the caller gave up on never runs, but outlives this call.
  auto why = std::make_shared<std::string>();
  const bool ran = this->run_on_loop_([this, copy, assigned, why]() {
    *assigned = this->add_automation_(*copy, why.get());
    return *assigned != 0;
  });
  if (error != nullptr)
    *error = *why;
  return ran ? *assigned : 0;
}

bool AutomationStorage::update_automation(uint32_t id, const AutomationConfig &new_config, std::string *error,
                                          bool *persisted) {
  return this->update_automation(id, AutomationConfig(new_config), error, persisted);
}

bool AutomationStorage::update_automation(uint32_t id, AutomationConfig &&new_config, std::string *error,
                                          bool *persisted) {
  auto copy = std::make_shared<AutomationConfig>(std::move(new_config));
  auto why = std::make_shared<std::string>();
  auto lasts = std::make_shared<bool>(false);
  const bool ok = this->run_on_loop_(
      [this, id, copy, why, lasts]() { return this->update_automation_(id, *copy, why.get(), lasts.get()); });
  if (error != nullptr)
    *error = *why;
  if (persisted != nullptr)
    *persisted = ok && *lasts;
  return ok;
}

bool AutomationStorage::remove_automation(uint32_t id, bool *persisted) {
  auto gone = std::make_shared<bool>(false);
  const bool ok = this->run_on_loop_([this, id, gone]() { return this->remove_automation_(id, gone.get()); });
  if (persisted != nullptr)
    *persisted = ok && *gone;
  return ok;
}

bool AutomationStorage::set_enable_automation(uint32_t id, bool enable, bool *persisted) {
  auto written = std::make_shared<bool>(false);
  const bool ok = this->run_on_loop_(
      [this, id, enable, written]() { return this->set_enable_automation_(id, enable, written.get()); });
  if (persisted != nullptr)
    *persisted = ok && *written;
  return ok;
}

void AutomationStorage::reset_all() {
  this->run_on_loop_([this]() {
    this->reset_all_();
    return true;
  });
}

RunResult AutomationStorage::run_automation(uint32_t id) {
  // Shared: a job the caller gave up on never runs, but outlives this call.
  auto result = std::make_shared<RunResult>(RunResult::REFUSED);
  this->run_on_loop_([this, id, result]() {
    *result = this->run_automation_(id);
    return *result == RunResult::STARTED;
  });
  return *result;
}

uint32_t AutomationStorage::add_automation_(AutomationConfig &config, std::string *error) {
  // A config built in a lambda meets no parser: past the limits, the next boot would leave its file
  // on flash and the rule would stop; nested deeper than the file reads back, it would not load.
  const RuleCounts counts = RuleCounts::of(config);
  if (!counts.reads_back(error) || !counts.within_limits(error)) {
    ESP_LOGE(TAG, "Refusing to add '%s': it is past the rule limits", config.name.c_str());
    return 0;
  }
  if (this->at_rule_limit()) {
    ESP_LOGE(TAG, "Refusing to add '%s': already at the %u automation limit", config.name.c_str(),
             static_cast<unsigned>(MAX_RULES_TO_ADD));
    if (error != nullptr)
      *error = TOO_MANY_RULES;
    return 0;
  }
  // A rule added now would take a place before some of them at the next boot, in name order.
  const std::string waiting = this->files_wait_reason();
  if (!waiting.empty()) {
    ESP_LOGE(TAG, "Refusing to add '%s': %u rules were left on flash for lack of memory", config.name.c_str(),
             static_cast<unsigned>(this->left_on_flash_.size()));
    if (error != nullptr)
      *error = waiting;
    return 0;
  }
  // has_room_to_save() logs the refusal with the figures.
  if (!this->has_room_to_save(config)) {
    if (error != nullptr)
      *error = NO_MEMORY_TO_SAVE;
    return 0;
  }
  // The log and the panel show the name, so it carries nothing they cannot.
  if (!check_name(config.name, error)) {
    ESP_LOGE(TAG, "Refusing to add a rule: its name is too long, not UTF-8 or carries a control character");
    return 0;
  }
  // A name short enough is its own file, so a second rule by that name would replace it.
  if (this->is_name_taken(config.name)) {
    ESP_LOGE(TAG, "Refusing to add '%s': that name is already in use", config.name.c_str());
    return 0;
  }

  // The job's own config: taken over, not copied.
  AutomationConfig cfg = std::move(config);
  cfg.id = this->allocate_id_();
  cfg.file = this->filename_for_(cfg.name, cfg.id);
  cfg.build_error.clear();
  cfg.last_run_ms.reset();
  // A file nothing loaded is one the loader refused, and it is kept for its author.
  if (file_exists(this->get_folder_path_() + "/" + cfg.file)) {
    ESP_LOGE(TAG, "Refusing to add '%s': a file the loader refused has that name", cfg.name.c_str());
    return 0;
  }
  // Measured with the id it is written with, which takes up to nine digits of the file.
  bool cut_short = false;
  if (!this->fits_a_file_(cfg, &cut_short)) {
    ESP_LOGE(TAG, "Refusing to add '%s': it does not fit a %u byte file", cfg.name.c_str(),
             static_cast<unsigned>(MAX_FILE_BYTES));
    return 0;
  }
  // The save would refuse it, and the build would first draw on the heap that just ran out.
  if (cut_short) {
    ESP_LOGE(TAG, "Refusing to add '%s': its document did not fit the heap", cfg.name.c_str());
    if (error != nullptr)
      *error = NOT_WRITTEN;
    return 0;
  }

  auto automation = RuntimeAutomation::build(this, cfg, error);
  if (automation == nullptr) {
    ESP_LOGE(TAG, "Failed to create automation '%s'", cfg.name.c_str());
    return 0;
  }
  // The file first, as the other stores do: a rule that would not survive a reboot is not added.
  if (!this->save_automation_to_file_(cfg)) {
    ESP_LOGE(TAG, "Refusing to add '%s': its file could not be written", cfg.name.c_str());
    if (error != nullptr)
      *error = NOT_WRITTEN;
    return 0;
  }
  this->subscribe_(*automation);

  this->config_storage_.add_config(std::move(cfg));
  this->automations_.push_back(std::move(automation));
  const AutomationConfig &added = this->config_storage_.get_all_configs().back();
  ESP_LOGD(TAG, "Added automation '%s' id=%u", added.name.c_str(), static_cast<unsigned>(added.id));
  this->start_watching_(*this->automations_.back());
  return added.id;
}

bool AutomationStorage::update_automation_(uint32_t id, AutomationConfig &new_config, std::string *error,
                                           bool *persisted) {
  int found = this->find_automation_index_by_id_(id);
  if (found < 0) {
    ESP_LOGW(TAG, "Automation id=%u not found", static_cast<unsigned>(id));
    return false;
  }
  auto index = static_cast<size_t>(found);
  const RuleCounts counts = RuleCounts::of(new_config);
  if (!counts.reads_back(error) || !counts.within_limits(error)) {
    ESP_LOGE(TAG, "Refusing to update automation id=%u: it is past the rule limits", static_cast<unsigned>(id));
    return false;
  }
  if (!this->has_room_to_save(new_config, &this->config_storage_.get_all_configs()[index])) {
    if (error != nullptr)
      *error = NO_MEMORY_TO_SAVE;
    return false;
  }

  // A name kept as it is passes, whatever an older firmware let it be, within the length limit the
  // boot cuts it to: a long name would be held a few times over through a save.
  const bool renamed = new_config.name != this->config_storage_.get_all_configs()[index].name;
  if (renamed ? !check_name(new_config.name, error) : !name_fits(new_config.name, error)) {
    ESP_LOGE(TAG, "Refusing to update automation id=%u: its name is too long, not UTF-8 or carries a control character",
             static_cast<unsigned>(id));
    return false;
  }
  if (this->is_name_taken(new_config.name, id)) {
    ESP_LOGE(TAG, "Refusing to rename automation id=%u to '%s': that name is already in use", static_cast<unsigned>(id),
             new_config.name.c_str());
    return false;
  }

  // The job's own config: taken over, not copied.
  AutomationConfig cfg = std::move(new_config);
  cfg.id = id;
  const AutomationConfig &current = this->config_storage_.get_all_configs()[index];
  const std::string old_file = current.file;
  // A rule keeps its file unless its name maps to another: the file may not be the canonical
  // one when that name was taken by a file the loader refused, or when boot could not move it.
  const std::string target = this->filename_for_(cfg.name, id);
  cfg.file = this->filename_for_(current.name, id) != target ? target : old_file;
  const bool renaming = cfg.file != old_file;
  // Its file would take another place in the boot's name order: past the files that wait, the next
  // boot would leave the rule on flash and load one of them in its stead.
  const std::string waiting = renaming ? this->files_wait_reason() : "";
  if (!waiting.empty()) {
    ESP_LOGE(TAG, "Refusing to rename automation id=%u: %u rules were left on flash for lack of memory",
             static_cast<unsigned>(id), static_cast<unsigned>(this->left_on_flash_.size()));
    if (error != nullptr)
      *error = waiting;
    return false;
  }
  // An edit is the same rule: when it last ran still holds.
  cfg.last_run_ms = current.last_run_ms;
  if (renaming && file_exists(this->get_folder_path_() + "/" + target)) {
    ESP_LOGE(TAG, "Refusing to rename automation id=%u to '%s': a file the loader refused has that name",
             static_cast<unsigned>(id), cfg.name.c_str());
    return false;
  }
  bool cut_short = false;
  if (!this->fits_a_file_(cfg, &cut_short)) {
    ESP_LOGE(TAG, "Refusing to update automation id=%u: it does not fit a %u byte file", static_cast<unsigned>(id),
             static_cast<unsigned>(MAX_FILE_BYTES));
    return false;
  }
  if (cut_short) {
    ESP_LOGE(TAG, "Refusing to update automation id=%u: its document did not fit the heap", static_cast<unsigned>(id));
    if (error != nullptr)
      *error = NOT_WRITTEN;
    return false;
  }

  cfg.build_error.clear();
  auto automation = RuntimeAutomation::build(this, cfg, error);
  if (automation == nullptr) {
    ESP_LOGE(TAG, "Failed to create updated automation '%s' id=%u", cfg.name.c_str(), static_cast<unsigned>(id));
    return false;
  }
  // The new file first, then the rule, then the old file: a write that fails leaves the rule as it
  // was, running and on flash, as the other stores do.
  if (!this->save_automation_to_file_(cfg)) {
    ESP_LOGE(TAG, "Refusing to update automation id=%u: its file could not be written", static_cast<unsigned>(id));
    if (error != nullptr)
      *error = NOT_WRITTEN;
    return false;
  }
  this->subscribe_(*automation);

  this->automations_[index] = std::move(automation);
  this->config_storage_.update_config(static_cast<uint8_t>(index), std::move(cfg));
  const AutomationConfig &updated = this->config_storage_.get_all_configs()[index];
  // The old file left whole brings the rule back under its old name at the next boot.
  const bool lasts = !renaming || this->delete_file_(old_file);
  if (persisted != nullptr)
    *persisted = lasts;
  ESP_LOGD(TAG, "Updated automation '%s' id=%u", updated.name.c_str(), static_cast<unsigned>(id));
  this->start_watching_(*this->automations_[index]);
  return true;
}

bool AutomationStorage::remove_automation_(uint32_t id, bool *persisted) {
  int found = this->find_automation_index_by_id_(id);
  if (found < 0) {
    ESP_LOGW(TAG, "Automation id=%u not found", static_cast<unsigned>(id));
    return false;
  }
  auto index = static_cast<size_t>(found);
  const AutomationConfig &config = this->config_storage_.get_all_configs()[index];
  const std::string name = config.name;
  const std::string file = config.file;

  this->automations_.erase(this->automations_.begin() + found);
  this->config_storage_.remove_config(static_cast<uint8_t>(index));
  // The rule is gone from memory either way; the caller says whether it stays gone.
  const bool gone = this->delete_file_(file);
  if (persisted != nullptr)
    *persisted = gone;
  ESP_LOGD(TAG, "Removed automation '%s' id=%u", name.c_str(), static_cast<unsigned>(id));
  return true;
}

bool AutomationStorage::set_enable_automation_(uint32_t id, bool enable, bool *persisted) {
  int found = this->find_automation_index_by_id_(id);
  if (found < 0) {
    ESP_LOGW(TAG, "Automation id=%u not found", static_cast<unsigned>(id));
    return false;
  }
  auto index = static_cast<size_t>(found);
  RuntimeAutomation *rule = this->automations_[index].get();
  const bool enabling = rule != nullptr && enable && !rule->is_enabled();
  if (rule != nullptr)
    rule->set_enabled(enable);
  AutomationConfig *config = this->config_storage_.get_config(static_cast<uint8_t>(index));
  // The write can fail on its own: the rule is live either way, but the caller has to be able
  // to say whether the change survives a reboot.
  bool written = false;
  if (config != nullptr) {
    config->enabled = enable;
    written = this->save_automation_to_file_(*config);
  }
  if (persisted != nullptr)
    *persisted = written;
  if (!written)
    ESP_LOGW(TAG, "Automation id=%u %s, but the change was not saved", static_cast<unsigned>(id),
             enable ? "enabled" : "disabled");
  if (enabling)
    this->start_watching_(*rule);
  return true;
}

RunResult AutomationStorage::run_automation_(uint32_t id) {
  const int found = this->find_automation_index_by_id_(id);
  if (found < 0) {
    ESP_LOGW(TAG, "Automation id=%u not found", static_cast<unsigned>(id));
    return RunResult::NOT_FOUND;
  }
  RuntimeAutomation *rule = this->automations_[static_cast<size_t>(found)].get();
  if (rule == nullptr) {
    ESP_LOGW(TAG, "Automation id=%u cannot run: it is not built", static_cast<unsigned>(id));
    return RunResult::NOT_BUILT;
  }
  // As a trigger would: an edit from inside its actions is refused, not run under it.
  bool started = false;
  this->drive(*rule, [&]() { started = rule->run_now(); });
  if (!started)
    ESP_LOGI(TAG, "Automation '%s' is already running", rule->get_name().c_str());
  return started ? RunResult::STARTED : RunResult::ALREADY_RUNNING;
}

bool AutomationStorage::is_running(uint32_t id) const {
  const int found = this->find_automation_index_by_id_(id);
  if (found < 0)
    return false;
  const RuntimeAutomation *rule = this->automations_[static_cast<size_t>(found)].get();
  return rule != nullptr && rule->is_running();
}

void AutomationStorage::note_run_(uint32_t id) {
  const int found = this->find_automation_index_by_id_(id);
  if (found >= 0)
    this->config_storage_.get_config(static_cast<uint8_t>(found))->last_run_ms = this->uptime_ms();
}

void AutomationStorage::reset_all_() {
  this->automations_.clear();
  for (const auto &config : this->config_storage_.get_all_configs())
    this->delete_file_(config.file);
  this->config_storage_.clear();
  // The rules the boot left on flash are rules too, and would come back at the next boot.
  for (const std::string &filename : this->left_on_flash_)
    this->delete_file_(filename);
  this->left_on_flash_.clear();
  for (const std::string &filename : this->past_limits_)
    this->delete_file_(filename);
  this->past_limits_.clear();
  this->next_id_ = 1;
  ESP_LOGD(TAG, "All automations removed");
}

// --- Files ---

// Built in the folded copy itself, character by character: a long name is held twice here, the
// name and its key, never the four strings a fold, a filter, a collapse and a trim would each take.
std::string AutomationStorage::name_key_(const std::string &name) const {
  std::string key = case_fold::fold_case(name);
  size_t length = 0;
  bool after_underscore = false;
  for (const char c : key) {
    const auto byte = static_cast<unsigned char>(c);
    char kept;
    // Non-ASCII passes through: dropped, every Cyrillic name would map to the same file.
    if (byte >= 0x80) {
      kept = c;
    } else if (std::isalnum(byte) != 0) {
      kept = static_cast<char>(std::tolower(byte));
    } else if (c == ' ' || c == '-' || c == '_') {
      kept = '_';
    } else {
      continue;
    }
    // A run of separators is one.
    if (kept == '_' && after_underscore)
      continue;
    after_underscore = kept == '_';
    key[length++] = kept;
  }
  key.resize(length);

  const size_t start = key.find_first_not_of('_');
  if (start == std::string::npos)
    return "automation";
  key.erase(key.find_last_not_of('_') + 1);
  key.erase(0, start);
  return key;
}

std::string AutomationStorage::get_folder_path_() const {
  return this->storage_backend_->get_base_path() + "/" + this->folder_path_;
}

// A key too long for a file name is cut and ends in "-<id>": no key has a '-', and ids are
// unique, so two keys never share a file.
std::string AutomationStorage::filename_for_(const std::string &name, uint32_t id) const {
  std::string stem = this->name_key_(name);
  if (stem.size() > MAX_FILENAME_BYTES) {
    const std::string tail = "-" + std::to_string(id);
    stem = truncate_utf8(stem, MAX_FILENAME_BYTES - tail.size());
    while (!stem.empty() && stem.back() == '_')
      stem.pop_back();
    stem += tail;
  }
  return stem + ".json";
}

bool AutomationStorage::is_name_taken(const std::string &name, uint32_t exclude_id) const {
  std::string wanted = this->name_key_(name);
  for (const auto &config : this->config_storage_.get_all_configs()) {
    if (config.id == exclude_id)
      continue;
    if (this->name_key_(config.name) == wanted)
      return true;
  }
  return false;
}

static bool condition_names(const ConditionConfig &condition, uint32_t key) {
  if (condition.type == ConditionType::INPUT && condition.sensor_id == key)
    return true;
  return std::any_of(condition.sub_conditions.begin(), condition.sub_conditions.end(),
                     [key](const ConditionConfig &sub) { return condition_names(sub, key); });
}

static bool names_binary_sensor(const AutomationConfig &config, uint32_t key) {
  const bool triggered = std::any_of(config.triggers.begin(), config.triggers.end(), [key](const TriggerConfig &t) {
    return t.source == SourceTrigger::INPUT && t.params.input.input_id == key;
  });
  return triggered || condition_names(config.condition, key);
}

std::vector<std::string> AutomationStorage::rules_naming_binary_sensor(uint32_t key) const {
  std::vector<std::string> names;
  for (const auto &config : this->config_storage_.get_all_configs()) {
    if (names_binary_sensor(config, key))
      names.push_back(config.name);
  }
  return names;
}

void AutomationStorage::rebuild_rules_naming_binary_sensor(uint32_t key) {
  this->rebuild_rules_([key](const AutomationConfig &config) { return names_binary_sensor(config, key); },
                       "input '" + binary_sensor_object_id(key) + "'");
}

uint32_t AutomationStorage::allocate_id_() {
  // Skip ids in use (a hand-written file can carry any), never hand out 0, and stay within
  // what a timer id can carry.
  while (true) {
    if (this->next_id_ == 0 || this->next_id_ > MAX_RULE_ID)
      this->next_id_ = 1;
    if (this->find_automation_index_by_id_(this->next_id_) < 0)
      return this->next_id_++;
    this->next_id_++;
  }
}

bool AutomationStorage::ensure_directory_exists_(const std::string &path) {
  struct stat st;
  if (stat(path.c_str(), &st) == 0)
    return S_ISDIR(st.st_mode);
  if (mkdir(path.c_str(), 0755) == 0) {
    ESP_LOGD(TAG, "Created directory: %s", path.c_str());
    return true;
  }
  ESP_LOGE(TAG, "Failed to create directory: %s", path.c_str());
  return false;
}

bool AutomationStorage::load_automation_from_file_(const std::string &filepath, NotLoaded *why, HeapRoom *ran_out) {
  FILE *file = fopen(filepath.c_str(), "r");
  if (file == nullptr) {
    ESP_LOGW(TAG, "Failed to open file: %s", filepath.c_str());
    return false;
  }
  fseek(file, 0, SEEK_END);
  int64_t file_size = ftell(file);
  fseek(file, 0, SEEK_SET);
  if (file_size <= 0 || file_size > static_cast<int64_t>(MAX_FILE_BYTES)) {
    ESP_LOGW(TAG, "Invalid file size: %" PRId64 " bytes for %s", file_size, filepath.c_str());
    fclose(file);
    return false;
  }

  const auto byte_count = static_cast<size_t>(file_size);
  std::unique_ptr<char[]> json_data(new char[byte_count + 1]);
  size_t read_size = fread(json_data.get(), 1, byte_count, file);
  fclose(file);
  if (read_size != byte_count) {
    ESP_LOGE(TAG, "Failed to read file completely: %s", filepath.c_str());
    return false;
  }
  json_data[read_size] = '\0';

  JsonDocument doc(this->json_allocator_());
  DeserializationError error = deserializeJson(doc, json_data.get());
  if (error) {
    ESP_LOGE(TAG, "JSON parse error in %s: %s", filepath.c_str(), error.c_str());
    if (error == DeserializationError::NoMemory) {
      if (why != nullptr)
        *why = NotLoaded::NO_MEMORY;
      // Read while the text and the parse still hold their memory, which they give back on return.
      if (ran_out != nullptr)
        *ran_out = this->heap_();
    }
    return false;
  }

  // A rule past the limits waits on flash for its author, counted. Any other refusal is the
  // loader's, a string longer than its key takes as a word it does not know.
  std::string past_limit;
  if (!RuleCounts::of(doc.as<JsonObjectConst>()).within_limits(&past_limit)) {
    ESP_LOGW(TAG, "%s left on flash: %s", filepath.c_str(), past_limit.c_str());
    if (why != nullptr)
      *why = NotLoaded::PAST_LIMITS;
    return false;
  }
  AutomationConfig config;
  std::string refused;
  if (!config.deserialize(doc.as<JsonObject>(), &refused)) {
    ESP_LOGE(TAG, "Failed to deserialize automation from %s%s%s", filepath.c_str(), refused.empty() ? "" : ": ",
             refused.c_str());
    return false;
  }
  config.file = filepath.substr(filepath.rfind('/') + 1);
  ESP_LOGD(TAG, "Loaded automation '%s' from %s", config.name.c_str(), filepath.c_str());
  this->config_storage_.add_config(std::move(config));
  return true;
}

// serialize() rebuilds every object_id from the live entity, so a reference that does not
// resolve would be written back as "". The file is the only record of it: keep it as it is.
static bool entity_missing(const ConditionConfig &condition) {
  switch (condition.type) {
    case ConditionType::INPUT:
      return find_binary_sensor(condition.sensor_id) == nullptr;
    case ConditionType::SWITCH:
      return find_switch(condition.sensor_id) == nullptr;
    case ConditionType::TEMPERATURE:
      return find_sensor(condition.sensor_id) == nullptr;
    case ConditionType::AND:
    case ConditionType::OR:
    case ConditionType::XOR:
      for (const auto &sub : condition.sub_conditions) {
        if (entity_missing(sub))
          return true;
      }
      return false;
    default:
      return false;
  }
}

static bool entity_missing(const ActionConfig &action) {
  return action.source == SourceAction::SWITCH && find_switch(action.params.switch_action.switch_id) == nullptr;
}

static bool entity_missing(const AutomationConfig &config) {
  for (const auto &trigger : config.triggers) {
    switch (trigger.source) {
      case SourceTrigger::INPUT:
        if (find_binary_sensor(trigger.params.input.input_id) == nullptr)
          return true;
        break;
      case SourceTrigger::SWITCH:
        if (find_switch(trigger.params.switch_trigger.switch_id) == nullptr)
          return true;
        break;
      case SourceTrigger::TEMPERATURE:
        if (find_sensor(trigger.params.temperature.sensor_id) == nullptr)
          return true;
        break;
      default:
        break;
    }
  }
  if (config.condition.is_valid() && entity_missing(config.condition))
    return true;
  for (const auto &action : config.actions) {
    if (entity_missing(action))
      return true;
  }
  for (const auto &action : config.else_actions) {
    if (entity_missing(action))
      return true;
  }
  return false;
}

bool AutomationStorage::fits_a_file_(const AutomationConfig &config, bool *cut_short) const {
  JsonDocument doc(this->json_allocator_());
  JsonObject obj = doc.to<JsonObject>();
  config.serialize(obj);
  *cut_short = doc.overflowed();
  return *cut_short || measureJson(doc) <= MAX_FILE_BYTES;
}

ArduinoJson::Allocator *AutomationStorage::json_allocator_() const {
  return ArduinoJson::detail::DefaultAllocator::instance();
}

namespace {
// ArduinoJson's writer onto a stdio stream; a short write shows in the count returned.
struct FileWriter {
  FILE *file;
  size_t write(uint8_t c) { return fputc(c, this->file) == EOF ? 0 : 1; }
  size_t write(const uint8_t *data, size_t length) { return fwrite(data, 1, length, this->file); }
};
}  // namespace

bool AutomationStorage::save_automation_to_file_(const AutomationConfig &config) {
  const std::string filepath = this->get_folder_path_() + "/" + config.file;

  if (entity_missing(config)) {
    ESP_LOGW(TAG, "Not writing '%s': an entity it names is missing and the reference would be lost",
             config.name.c_str());
    return false;
  }
  // The file API can delete the folder while the device runs: made again, as the other stores do.
  if (!this->ensure_directory_exists_(this->get_folder_path_()))
    return false;

  JsonDocument doc(this->json_allocator_());
  JsonObject obj = doc.to<JsonObject>();
  config.serialize(obj);
  // A member the heap could not hold is left out and the rest still serializes: a file of a rule
  // with actions or its condition missing, which the next boot would load as it stands.
  if (doc.overflowed()) {
    ESP_LOGE(TAG, "Not writing '%s': its document did not fit the heap", config.name.c_str());
    return false;
  }
  size_t json_size = measureJson(doc);
  if (json_size == 0 || json_size > MAX_FILE_BYTES) {
    ESP_LOGE(TAG, "Failed to serialize automation '%s': %u bytes", config.name.c_str(),
             static_cast<unsigned>(json_size));
    return false;
  }
  // Written beside the target and renamed over it: a write that fails or loses power leaves
  // the old file whole. The close is where a full filesystem shows up.
  const std::string tmp = filepath + ".tmp";
  FILE *file = fopen(tmp.c_str(), "w");
  if (file == nullptr) {
    ESP_LOGE(TAG, "Failed to open '%s' for writing", tmp.c_str());
    return false;
  }
  // Straight into the file through its stdio buffer: a buffer of the rule's own size would be one
  // more block of up to 16 KiB while the rule and its document are held.
  FileWriter writer{file};
  const size_t written = serializeJson(doc, writer);
  const bool closed = fclose(file) == 0;
  if (written != json_size || !closed || rename(tmp.c_str(), filepath.c_str()) != 0) {
    ESP_LOGE(TAG, "Failed to write '%s'", filepath.c_str());
    remove(tmp.c_str());
    return false;
  }
  ESP_LOGD(TAG, "Saved automation '%s' to '%s' (%u bytes)", config.name.c_str(), filepath.c_str(),
           static_cast<unsigned>(json_size));
  return true;
}

bool AutomationStorage::remove_file_(const std::string &filepath) { return remove(filepath.c_str()) == 0; }

bool AutomationStorage::delete_file_(const std::string &filename) {
  const std::string filepath = this->get_folder_path_() + "/" + filename;
  if (this->remove_file_(filepath)) {
    ESP_LOGD(TAG, "Deleted automation file: %s", filepath.c_str());
    return true;
  }
  // Gone already — someone deleted it over the file API — and there is nothing to drop.
  // Writing here would put a file the loader refuses back under a name nothing can reuse. A stat
  // that fails for another reason says nothing: the file may still be there, so it is blanked.
  struct stat st;
  if (stat(filepath.c_str(), &st) != 0 && errno == ENOENT)
    return true;
  // Blank it: left whole, the loader reads it back at the next boot and the rule this call
  // was dropping returns — beside its rename as a second copy, or from the dead.
  ESP_LOGW(TAG, "Failed to delete file: %s", filepath.c_str());
  FILE *blank = fopen(filepath.c_str(), "w");
  const bool blanked = blank != nullptr && fclose(blank) == 0;
  if (!blanked)
    ESP_LOGE(TAG, "Failed to blank stale automation file: %s", filepath.c_str());
  return blanked;
}

// The folder is writable by hand, so ids and names are re-established from what was loaded.
// Returns which configs changed, index-aligned with config_storage_.
std::vector<bool> AutomationStorage::resolve_duplicates_() {
  std::vector<bool> changed(this->config_storage_.size(), false);

  uint32_t max_id = 0;
  for (size_t i = 0; i < this->config_storage_.size(); i++) {
    AutomationConfig *cfg = this->config_storage_.get_config(static_cast<uint8_t>(i));
    if (cfg != nullptr && cfg->id > max_id && cfg->id <= MAX_RULE_ID)
      max_id = cfg->id;
  }
  this->next_id_ = max_id + 1;

  std::vector<uint32_t> seen;
  seen.reserve(this->config_storage_.size());
  for (size_t i = 0; i < this->config_storage_.size(); i++) {
    AutomationConfig *cfg = this->config_storage_.get_config(static_cast<uint8_t>(i));
    if (cfg == nullptr)
      continue;
    if (cfg->id == 0 || cfg->id > MAX_RULE_ID || std::find(seen.begin(), seen.end(), cfg->id) != seen.end()) {
      uint32_t fresh = this->allocate_id_();
      ESP_LOGD(TAG, "Automation '%s': id %u -> %u", cfg->name.c_str(), static_cast<unsigned>(cfg->id),
               static_cast<unsigned>(fresh));
      cfg->id = fresh;
      changed[i] = true;
    }
    seen.push_back(cfg->id);
  }

  // A name an older firmware saved past the limit is cut to what a save takes, so the rule saves,
  // and switches on and off from the dashboard, as any other; its file is written to match. A cut
  // that meets another rule's name is told apart below, as any two names alike are.
  for (size_t i = 0; i < this->config_storage_.size(); i++) {
    AutomationConfig *cfg = this->config_storage_.get_config(static_cast<uint8_t>(i));
    if (cfg == nullptr || name_fits(cfg->name))
      continue;
    std::string cut = fit_name(cfg->name);
    ESP_LOGW(TAG, "Automation '%s': name cut to %u characters, '%s'", cfg->name.c_str(),
             static_cast<unsigned>(NAME_MAX_LENGTH), cut.c_str());
    cfg->name = std::move(cut);
    changed[i] = true;
  }

  for (size_t i = 0; i < this->config_storage_.size(); i++) {
    AutomationConfig *cfg = this->config_storage_.get_config(static_cast<uint8_t>(i));
    if (cfg == nullptr || !this->is_name_taken(cfg->name, cfg->id))
      continue;
    std::string original = cfg->name;
    // A name the number would take past the limit gives up its end for it, as a schedule's does:
    // otherwise the renamed rule could not be saved again as it is. Any other keeps every byte,
    // one that is not UTF-8 too, which a cut would end at its first bad byte. Such a name gives up
    // bytes only past the byte limit, or the next boot cuts it again and it meets the same name.
    for (uint32_t suffix = 2; suffix <= MAX_AUTOMATIONS + 2; suffix++) {
      std::string tail = " " + std::to_string(suffix);
      std::string base = original;
      size_t chars;
      bool control;
      if (!case_fold::count_chars(base, &chars, &control) && base.size() + tail.size() > 4 * NAME_MAX_LENGTH)
        base.resize(4 * NAME_MAX_LENGTH - tail.size());
      // The bytes cut can take the bad one with them, leaving a name the number is counted after.
      if (case_fold::count_chars(base, &chars, &control) && chars + tail.size() > NAME_MAX_LENGTH)
        base = case_fold::cut_chars(base, NAME_MAX_LENGTH - tail.size());
      std::string candidate = base + tail;
      if (!this->is_name_taken(candidate, cfg->id)) {
        cfg->name = candidate;
        break;
      }
    }
    if (cfg->name == original) {
      ESP_LOGE(TAG, "No free name for a second '%s'; leaving the duplicate as it is", original.c_str());
      continue;
    }
    ESP_LOGW(TAG, "Two automations named '%s'; renamed one to '%s'", original.c_str(), cfg->name.c_str());
    changed[i] = true;
  }
  return changed;
}

// Put each config in the file its name maps to. Two rounds so a config squatting on another's
// canonical filename vacates before the owner writes there.
void AutomationStorage::normalize_filenames_(const std::vector<bool> &changed) {
  const size_t count = this->config_storage_.size();
  if (count == 0)
    return;

  std::vector<std::string> canonical;
  std::vector<std::string> loaded;
  canonical.reserve(count);
  loaded.reserve(count);
  // While files wait on flash a move could take a rule past them in the boot's name order, and the
  // next boot would leave it there: each stays in its file until none waits.
  const bool stay = !this->left_on_flash_.empty();
  for (const auto &config : this->config_storage_.get_all_configs()) {
    canonical.push_back(stay ? config.file : this->filename_for_(config.name, config.id));
    loaded.push_back(config.file);
  }

  const std::string folder_path = this->get_folder_path_();
  std::vector<std::string> occupied;

  for (int round = 0; round < 2; round++) {
    for (size_t i = 0; i < count; i++) {
      AutomationConfig *cfg = this->config_storage_.get_config(static_cast<uint8_t>(i));
      if (cfg == nullptr)
        continue;

      const std::string from = cfg->file;
      const bool moved = from != canonical[i];
      const bool restamped = i < changed.size() && changed[i];
      if (!moved && !restamped)
        continue;

      const bool vacating = moved && std::find(canonical.begin(), canonical.end(), from) != canonical.end();
      if (vacating != (round == 0))
        continue;

      // A rule that stays put holds `from`, so whoever that file is named after must not take it.
      if (std::find(occupied.begin(), occupied.end(), canonical[i]) != occupied.end()) {
        ESP_LOGW(TAG, "Not writing '%s': another automation is still stored there", canonical[i].c_str());
        if (moved)
          occupied.push_back(from);
        continue;
      }
      // A target nothing loaded from is a file the loader refused: it stays, the rule stays put.
      if (moved && std::find(loaded.begin(), loaded.end(), canonical[i]) == loaded.end() &&
          file_exists(folder_path + "/" + canonical[i])) {
        ESP_LOGW(TAG, "Not writing '%s': a file the loader refused is there; leaving '%s' in place",
                 canonical[i].c_str(), from.c_str());
        occupied.push_back(from);
        continue;
      }

      App.feed_wdt();
      cfg->file = canonical[i];
      if (!this->save_automation_to_file_(*cfg)) {
        cfg->file = from;
        ESP_LOGW(TAG, "Could not write '%s'; leaving '%s' in place", canonical[i].c_str(), from.c_str());
        if (moved)
          occupied.push_back(from);
        continue;
      }

      if (!moved)
        continue;
      ESP_LOGD(TAG, "Renamed automation file for '%s': %s -> %s", cfg->name.c_str(), from.c_str(),
               canonical[i].c_str());
      if (vacating)
        continue;
      this->delete_file_(from);
    }
  }
}

// --- Room on the heap ---

HeapRoom AutomationStorage::heap_() const {
  HeapRoom heap;
#ifdef USE_ESP32
  // What new and std::string draw on: MALLOC_CAP_INTERNAL alone also counts IRAM that only 32-bit
  // loads can use, so a check would pass on bytes no allocation here can take.
  heap.free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  heap.largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
  heap.free = SIZE_MAX;
  heap.largest_block = SIZE_MAX;
#endif
  return heap;
}

// The members of a group and of the groups in it, each in one group's list.
static size_t members_of(const ConditionConfig &condition) {
  size_t members = condition.sub_conditions.size();
  for (const ConditionConfig &sub : condition.sub_conditions)
    members += members_of(sub);
  return members;
}

// The block a save asks for once its config is built: one that holds the lists its build reserves,
// each at its size, together, so each finds room as it comes however fragmented the rest; or the
// name, which its key copies.
static size_t block_to_save(const AutomationConfig &config) {
  return std::max(config.name.size() + 1,
                  config.triggers.size() * sizeof(CompiledTrigger) +
                      (config.actions.size() + config.else_actions.size()) * sizeof(CompiledAction) +
                      members_of(config.condition) * sizeof(CompiledCondition));
}

// A refused save or parse logs the figures it was refused on: free and its need, the largest block
// and its need. Formatted in place, with nothing built on the heap it found short.
static bool short_of_memory(const char *what, const char *name, const HeapRoom &heap, size_t free_needed,
                            size_t block_needed) {
  const bool named = name != nullptr;
  ESP_LOGW(TAG, "Not enough free memory to %s%s%s%s (%u bytes free, %u needed; largest block %u, %u needed)", what,
           named ? " '" : "", named ? name : "", named ? "'" : "", static_cast<unsigned>(heap.free),
           static_cast<unsigned>(free_needed), static_cast<unsigned>(heap.largest_block),
           static_cast<unsigned>(block_needed));
  return false;
}

bool AutomationStorage::has_room_to_save(const AutomationConfig &config, const AutomationConfig *replaced) const {
  const HeapRoom heap = this->heap_();
  // new aborts on a block the heap does not have, whatever the total: a rule that does not grow is
  // built beside the one it replaces all the same.
  const size_t block = block_to_save(config);
  // One that holds no more than the rule it replaces takes no room, as for a schedule: a rule can
  // always be switched off or cut down. What the engine gives a rule, its file name and its build
  // error, counts on neither side: the config has none of it until it is stored.
  const bool grows = replaced == nullptr || config.own_heap_bytes() > replaced->own_heap_bytes();
  // What it replaces goes once it is stored: the heap as read needs that much less.
  const size_t freed = replaced != nullptr ? replaced->own_heap_bytes() : 0;
  const size_t keep = SAVE_HEAP_KEEP_BYTES + SAVE_HEAP_FACTOR * config.heap_bytes();
  const size_t needed = !grows ? 0 : keep > freed ? keep - freed : 0;
  if (heap.largest_block >= block && heap.free >= needed)
    return true;
  return short_of_memory("save", config.name.c_str(), heap, needed, block);
}

bool AutomationStorage::has_block_to_parse(const RuleCounts &counts) const {
  const HeapRoom heap = this->heap_();
  if (heap.largest_block >= counts.lists_bytes() && heap.free >= counts.parse_bytes())
    return true;
  return short_of_memory("read a rule", nullptr, heap, counts.parse_bytes(), counts.lists_bytes());
}

// The block a file's text is read into, its parse gone before the services start.
static_assert(MAX_FILE_BYTES < LOAD_HEAP_FLOOR_BLOCK, "the boot's block holds the largest file it reads");
#ifdef USE_ESP32
// A rule at every limit asks for no block the boot does not keep: its config's lists side by side
// with its file's text, and its build's once the text is gone. The sizes are the ESP32's; the
// host's are larger and its heap has no floor.
static_assert(MAX_FILE_BYTES + 1 + MAX_TRIGGERS * sizeof(TriggerConfig) + 2 * MAX_ACTIONS * sizeof(ActionConfig) +
                      MAX_CONDITIONS * sizeof(ConditionConfig) <=
                  LOAD_HEAP_FLOOR_BLOCK,
              "a rule at the limits fits the boot's block beside its file's text");
static_assert(MAX_TRIGGERS * sizeof(CompiledTrigger) + 2 * MAX_ACTIONS * sizeof(CompiledAction) +
                      MAX_CONDITIONS * sizeof(CompiledCondition) <=
                  LOAD_HEAP_FLOOR_BLOCK,
              "a rule at the limits is built within the boot's block");
#endif

bool AutomationStorage::has_room_to_load_(size_t to_build, HeapRoom *seen) const {
  const HeapRoom heap = this->heap_();
  if (seen != nullptr)
    *seen = heap;
  return heap.free >= LOAD_HEAP_FLOOR_BYTES + to_build && heap.largest_block >= LOAD_HEAP_FLOOR_BLOCK;
}

void AutomationStorage::leave_on_flash_(const std::string &filename) {
  ESP_LOGW(TAG, "'%s' left on flash: not enough free memory", filename.c_str());
  this->left_on_flash_.push_back(filename);
}

void AutomationStorage::leave_on_flash_(const std::string &filename, const HeapRoom &seen) {
  ESP_LOGW(TAG, "'%s' left on flash: not enough free memory to read it (%u bytes free; largest block %u)",
           filename.c_str(), static_cast<unsigned>(seen.free), static_cast<unsigned>(seen.largest_block));
  this->left_on_flash_.push_back(filename);
}

void AutomationStorage::leave_on_flash_(const std::string &filename, const HeapRoom &seen, size_t to_build) {
  ESP_LOGW(TAG, "'%s' left on flash: not enough free memory (%u bytes free, %u needed; largest block %u, %u needed)",
           filename.c_str(), static_cast<unsigned>(seen.free), static_cast<unsigned>(LOAD_HEAP_FLOOR_BYTES + to_build),
           static_cast<unsigned>(seen.largest_block), static_cast<unsigned>(LOAD_HEAP_FLOOR_BLOCK));
  this->left_on_flash_.push_back(filename);
}

// Marks the name in a list of them in name order.
static void mark_there(const std::vector<std::string> &names, std::vector<bool> &there, const char *name) {
  const auto found = std::lower_bound(names.begin(), names.end(), name,
                                      [](const std::string &entry, const char *key) { return entry < key; });
  if (found != names.end() && *found == name)
    there[found - names.begin()] = true;
}

static void keep_there(std::vector<std::string> &names, const std::vector<bool> &there) {
  size_t kept = 0;
  for (size_t i = 0; i < names.size(); i++) {
    if (!there[i])
      continue;
    // A string moved onto itself is left empty.
    if (kept != i)
      names[kept] = std::move(names[i]);
    kept++;
  }
  names.resize(kept);
}

// The file API deletes them, or moves them out, without the engine: the folder says which are still
// there. One pass over it for both lists rather than a lookup for each name; each list is in name
// order, as the boot read it.
void AutomationStorage::prune_not_loaded_() {
  if (this->left_on_flash_.empty() && this->past_limits_.empty())
    return;
  errno = 0;
  DIR *dir = opendir(this->get_folder_path_().c_str());
  if (dir == nullptr) {
    // A folder deleted over the file API took them with it; any other failure says nothing.
    if (errno == ENOENT) {
      this->left_on_flash_.clear();
      this->past_limits_.clear();
    }
    return;
  }
  std::vector<bool> left_there(this->left_on_flash_.size(), false);
  std::vector<bool> past_there(this->past_limits_.size(), false);
  errno = 0;
  while (struct dirent *entry = readdir(dir)) {
    mark_there(this->left_on_flash_, left_there, entry->d_name);
    mark_there(this->past_limits_, past_there, entry->d_name);
  }
  // readdir ends on an error as at the end: a pass cut short saw only part of the folder.
  const bool read_whole = errno == 0;
  closedir(dir);
  if (!read_whole)
    return;
  keep_there(this->left_on_flash_, left_there);
  keep_there(this->past_limits_, past_there);
}

const std::vector<std::string> &AutomationStorage::left_on_flash() {
  this->prune_not_loaded_();
  return this->left_on_flash_;
}

const std::vector<std::string> &AutomationStorage::past_limits() {
  this->prune_not_loaded_();
  return this->past_limits_;
}

std::vector<std::string> AutomationStorage::not_loaded() {
  this->prune_not_loaded_();
  std::vector<std::string> names;
  names.reserve(this->left_on_flash_.size() + this->past_limits_.size());
  std::merge(this->left_on_flash_.begin(), this->left_on_flash_.end(), this->past_limits_.begin(),
             this->past_limits_.end(), std::back_inserter(names));
  return names;
}

bool AutomationStorage::at_rule_limit() {
  // The files past the limits count: cut down to them over the file API, they load at the next boot.
  return this->config_storage_.size() + this->past_limits().size() >= MAX_RULES_TO_ADD;
}

std::string AutomationStorage::files_wait_reason() {
  const size_t waiting = this->left_on_flash().size();
  if (waiting == 0)
    return "";
  return (waiting == 1 ? std::string("1 saved rule was not loaded for lack of memory; delete it")
                       : std::to_string(waiting) + " saved rules were not loaded for lack of memory; delete them") +
         FILES_WAIT_REASON_END;
}

int AutomationStorage::find_automation_index_by_id_(uint32_t id) const {
  const auto &configs = this->config_storage_.get_all_configs();
  for (size_t i = 0; i < configs.size(); i++) {
    if (configs[i].id == id)
      return static_cast<int>(i);
  }
  return -1;
}

// --- dump_config ---

void AutomationStorage::dump_config() {
  ESP_LOGCONFIG(TAG, "Automations:");
  if (this->storage_backend_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Storage: %s", this->storage_backend_->get_filesystem_type());
    ESP_LOGCONFIG(TAG, "  Folder: %s", this->get_folder_path_().c_str());
  }
  ESP_LOGCONFIG(TAG, "  Time source: %s", YESNO(this->rtc_ != nullptr));
  ESP_LOGCONFIG(TAG, "  Total: %u", static_cast<unsigned>(this->config_storage_.size()));
  this->prune_not_loaded_();
  if (!this->left_on_flash_.empty())
    ESP_LOGCONFIG(TAG, "  Left on flash for lack of memory: %u", static_cast<unsigned>(this->left_on_flash_.size()));
  if (!this->past_limits_.empty())
    ESP_LOGCONFIG(TAG, "  Left on flash past the rule limits: %u", static_cast<unsigned>(this->past_limits_.size()));

  const auto &configs = this->config_storage_.get_all_configs();
  for (size_t i = 0; i < configs.size(); i++) {
    const auto &config = configs[i];
    const bool built = i < this->automations_.size() && this->automations_[i] != nullptr;
    ESP_LOGCONFIG(TAG, "  [%u] id=%u '%s' %s%s%s%s", static_cast<unsigned>(i), static_cast<unsigned>(config.id),
                  config.name.c_str(), config.enabled ? "enabled" : "disabled",
                  built ? "" : " (not built: ", built ? "" : config.build_error.c_str(), built ? "" : ")");
    for (const auto &trigger : config.triggers)
      this->print_trigger_info_(trigger, 4);
    if (config.condition.is_valid())
      this->print_condition_info_(config.condition, 4);
    for (const auto &action : config.actions)
      this->print_action_info_(action, 4);
    for (const auto &action : config.else_actions)
      this->print_action_info_(action, 6);
  }
}

void AutomationStorage::print_trigger_info_(const TriggerConfig &trigger, int indent) {
  std::string pad(indent, ' ');
  switch (trigger.source) {
    case SourceTrigger::INPUT:
      ESP_LOGCONFIG(TAG, "%sTrigger: input %s 0x%08X", pad.c_str(),
                    EnumUtils::input_trigger_type_to_string(trigger.params.input.type),
                    static_cast<unsigned>(trigger.params.input.input_id));
      break;
    case SourceTrigger::SWITCH:
      ESP_LOGCONFIG(TAG, "%sTrigger: switch %s 0x%08X", pad.c_str(),
                    EnumUtils::switch_trigger_type_to_string(trigger.params.switch_trigger.type),
                    static_cast<unsigned>(trigger.params.switch_trigger.switch_id));
      break;
    case SourceTrigger::TEMPERATURE:
      ESP_LOGCONFIG(TAG, "%sTrigger: temperature %s 0x%08X (%.2f / %.2f..%.2f)", pad.c_str(),
                    EnumUtils::temperature_trigger_type_to_string(trigger.params.temperature.type),
                    static_cast<unsigned>(trigger.params.temperature.sensor_id), trigger.params.temperature.threshold,
                    trigger.params.temperature.min_threshold, trigger.params.temperature.max_threshold);
      break;
    case SourceTrigger::CRON:
      ESP_LOGCONFIG(
          TAG, "%sTrigger: cron '%s' (%s)", pad.c_str(), trigger.cron_string().c_str(),
          trigger.cron_preset.has_value() ? EnumUtils::cron_preset_to_string(*trigger.cron_preset) : "no preset");
      break;
    case SourceTrigger::STARTUP:
      ESP_LOGCONFIG(TAG, "%sTrigger: startup", pad.c_str());
      break;
    case SourceTrigger::CONDITION:
      ESP_LOGCONFIG(TAG, "%sTrigger: condition", pad.c_str());
      break;
    default:
      ESP_LOGCONFIG(TAG, "%sTrigger: none", pad.c_str());
      break;
  }
}

void AutomationStorage::print_condition_info_(const ConditionConfig &condition, int indent) {
  std::string pad(indent, ' ');
  switch (condition.type) {
    case ConditionType::INPUT:
      ESP_LOGCONFIG(TAG, "%sCondition: input 0x%08X is %s", pad.c_str(), static_cast<unsigned>(condition.sensor_id),
                    EnumUtils::input_condition_state_to_string(condition.state));
      break;
    case ConditionType::SWITCH:
      ESP_LOGCONFIG(TAG, "%sCondition: switch 0x%08X is %s", pad.c_str(), static_cast<unsigned>(condition.sensor_id),
                    EnumUtils::input_condition_state_to_string(condition.state));
      break;
    case ConditionType::TEMPERATURE:
      ESP_LOGCONFIG(TAG, "%sCondition: temperature %s 0x%08X (%.2f / %.2f..%.2f)", pad.c_str(),
                    EnumUtils::temperature_condition_type_to_string(condition.temperature_type),
                    static_cast<unsigned>(condition.sensor_id), condition.threshold, condition.min_threshold,
                    condition.max_threshold);
      break;
    case ConditionType::AND:
    case ConditionType::OR:
    case ConditionType::XOR:
      ESP_LOGCONFIG(TAG, "%sCondition: %s", pad.c_str(), EnumUtils::condition_type_to_string(condition.type));
      for (const auto &sub : condition.sub_conditions)
        this->print_condition_info_(sub, indent + 2);
      break;
    default:
      break;
  }
}

void AutomationStorage::print_action_info_(const ActionConfig &action, int indent) {
  std::string pad(indent, ' ');
  switch (action.source) {
    case SourceAction::SWITCH:
      ESP_LOGCONFIG(TAG, "%sAction: switch %s 0x%08X", pad.c_str(),
                    EnumUtils::switch_action_type_to_string(action.params.switch_action.type),
                    static_cast<unsigned>(action.params.switch_action.switch_id));
      break;
    case SourceAction::DELAY:
      ESP_LOGCONFIG(TAG, "%sAction: delay %u ms", pad.c_str(), static_cast<unsigned>(action.params.delay.delay_ms));
      break;
    case SourceAction::CLIMATE:
      if (action.climate != nullptr) {
        ESP_LOGCONFIG(TAG, "%sAction: climate %s '%s'", pad.c_str(),
                      EnumUtils::climate_action_type_to_string(action.climate->step.type),
                      action.climate->climate.c_str());
        break;
      }
      [[fallthrough]];
    default:
      ESP_LOGCONFIG(TAG, "%sAction: none", pad.c_str());
      break;
  }
}

}  // namespace automations
}  // namespace esphome
