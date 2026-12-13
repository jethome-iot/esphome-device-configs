#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>
#include <vector>
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/filesystem_storage_abstract/filesystem_storage_abstract.h"
#include "esphome/components/json/json_util.h"
#include "esphome/components/mqtt_config/mqtt_config.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#ifdef USE_WEBSERVER_SORTING
#include "esphome/components/web_server/web_server.h"
#endif
#include "payload.h"
#include "slot_config.h"

namespace esphome::mqtt_subscriptions {

// What a slot does this boot: OFF runs nothing (disabled, invalid, no room), SUSPENDED has its
// entity but no subscription (the crash guard), WAITING has no message or no broker.
enum class SlotState : uint8_t { OFF, WAITING, OK, ERROR, SUSPENDED };

// MQTT topics read into entities: a fixed number of slots, saved as a JSON file on the user
// storage and set from the dashboard. Each enabled slot is one sensor, binary sensor or text
// sensor, created at boot; changes apply at the next one.
class MqttSubscriptions : public Component {
 public:
  MqttSubscriptions();

  // Before entity settings apply at HARDWARE + 1, so a relay can bind to a slot.
  float get_setup_priority() const override { return setup_priority::HARDWARE + 3.0f; }
  void setup() override;
  void dump_config() override;

  // --- Codegen ---
  void set_config(mqtt_config::MqttConfig *config) { this->config_ = config; }
  void set_storage(filesystem_storage_abstract::FilesystemStorageAbstract *storage) { this->storage_ = storage; }
  void set_folder_path(const char *folder) { this->folder_ = folder; }
  void set_max_slots(uint8_t count) { this->max_slots_ = count; }
  // A unit a Number slot may take, with its index in codegen's string table.
  void add_unit(const char *unit, uint8_t uom_index);
  // "<prefix> 1" … "<prefix> <count>": the names temperature probes take after this setup.
  void reserve_sensor_names(const char *prefix, uint8_t count);
  // The same for the virtual inputs' pool, registered after this setup with its free slots hidden.
  void reserve_binary_sensor_names(const char *prefix, uint8_t count);
#ifdef USE_WEBSERVER_SORTING
  void set_web_server_sorting(web_server::WebServer *server, uint64_t group, float weight);
#endif

  // --- Device API, loop task ---
  enum class Result : uint8_t { OK, INVALID, STORAGE, NEWER_FILE, LOW_MEMORY };
  // 200, 400, 503, 503, 503.
  static int http_status(Result result);
  // GET /mqtt/subscriptions: every slot as saved, with what runs. Reads the file again only
  // when it changed since the last look or the last read did not finish. False, with nothing
  // written, when there is no room_to_answer() for the slots as they stand after that look.
  bool write_api_json(JsonObject root);
  // POST /mqtt/subscriptions: saves or clears one slot. `message` is the answer either way.
  Result post(JsonObjectConst body, std::string *message, bool *reboot_required);

  // --- Any task: they read only what codegen set, the heap and atomics ---
  // A saved slot differs from what runs, or the crash guard suspended the slots this boot.
  bool reboot_required() const { return this->pending_any_.load(); }
  // Room in internal RAM for the GET's answer now; the dashboard asks before it goes to the loop
  // task, and answers 503 without it. write_api_json() asks again after its look at the file.
  bool room_to_answer() const;
  size_t max_slots() const { return this->max_slots_; }

  // --- Loop task; slots 0-based, out of range is off and empty ---
  // Has an entity this boot.
  bool active(size_t slot) const;
  // The running name, "" when not active.
  const std::string &name(size_t slot) const;
  // A message arrived this boot.
  bool has_value(size_t slot) const;
  // "21.5 °C", "On" / "Off", the text; "" while the entity has no value.
  std::string value_text(size_t slot) const;
  SlotState state(size_t slot) const;
  // The crash guard keeps every slot off the broker this boot.
  bool suspended() const { return this->suspended_; }

  static const char *state_key(SlotState state);

 protected:
  struct Running {
    EntityBase *entity{nullptr};  // of the slot's kind; nullptr when the slot runs nothing
    std::string off_reason;       // why an enabled slot runs nothing
    bool has_message{false};
    uint64_t last_ms{0};
    std::string raw;
    std::string error;
  };
  // What a stat() of the file saw, to notice a rewrite nobody announced.
  struct Seen {
    bool failed{false};  // stat() failed for another reason than a missing file
    bool exists{false};
    int64_t size{0};
    time_t mtime{0};
    bool operator==(const Seen &other) const {
      return this->failed == other.failed && this->exists == other.exists && this->size == other.size &&
             this->mtime == other.mtime;
    }
  };

  // 64 bits: a value may go unchanged longer than millis() takes to wrap, 49.7 days.
  virtual uint64_t now_ms_() const { return millis_64(); }
  void on_message_(const std::string &topic, const std::string &payload);

  std::string folder_path_() const;
  std::string file_path_() const;
  // Virtual, as stat_file_ and read_bytes_: the host cannot run out of memory on cue.
  virtual Serialized serialize_(const std::vector<SlotConfig> &slots, std::string &out) const {
    return serialize_file(slots, out, FILE_MAX);
  }
  // Virtual, as read_bytes_: the host cannot make a filesystem fail on cue.
  virtual Seen stat_file_() const;
  // The file's `size` bytes; false when they could not all be read now.
  virtual bool read_bytes_(const std::string &path, size_t size, std::string &out) const;
  // Internal RAM and PSRAM as heap_caps reports them (no PSRAM: 0). Virtual so the tests can run
  // short of it; the host has no limit and no PSRAM.
  struct Heap {
    size_t free{SIZE_MAX};
    size_t largest{SIZE_MAX};
    size_t psram_free{0};
    size_t psram_largest{0};
  };
  virtual Heap heap_() const;
  // Whether PSRAM takes a JSON document of about `size` bytes whose longest string is `longest`:
  // json::SpiRamAllocator falls back to internal RAM for what PSRAM cannot hold, block by block,
  // so a nearly full PSRAM, or one without a block for that string, counts as none.
  static bool psram_takes(const Heap &heap, size_t size, size_t longest);
  // A read of a file of `size` bytes leaves HEAP_FLOOR to the rest of the device. read_need_() is
  // what it takes beyond the floor.
  bool room_to_read_(size_t size) const;
  size_t read_need_(size_t size, bool psram) const;
  // So does a write of a file of about `size` bytes: the slots copied once more, the document
  // the file is built in, with a copy of every string, and its whole text in one block.
  // write_need_() is what that takes beyond the floor.
  bool room_to_write_(size_t size) const;
  size_t write_need_(size_t size, bool psram) const;
  // The answer's document, every slot at its longest and the saved strings a hand-written file
  // holds past a save's limits on top: what room_to_answer() counts for it.
  size_t answer_document_() const;
  // The block the text of a file of about `size` bytes is built in.
  static size_t write_text_(size_t size);
  // Reads and parses the file; a broken one is renamed to .bad when `rename_bad`. One that
  // could not be read now (FAILED: the filesystem, or too little memory to read it) is left
  // alone, and so is what was last seen of it.
  SlotFile read_file_(bool rename_bad);
  bool write_file_(const std::vector<SlotConfig> &slots);
  // The slots the next boot would run from what was read; a FAILED read changes nothing.
  void take_saved_(const SlotFile &file);
  void check_file_();
  // The saved slot changes what the next boot runs: a slot that runs nothing now and is not
  // enabled in the file stays as it is, invalid or not.
  bool slot_pending_(size_t index) const;
  void update_pending_();
  // Follows saved_ for room_to_answer(), which any task asks.
  void count_answer_strings_();

  void start_slot_(size_t index);
  EntityBase *create_entity_(size_t index, const SlotConfig &slot);
  // Why the slot's name is taken (by another slot, another entity of its kind, a temperature
  // probe or a virtual input), "" when it is not. `others` are the slots to compare with, by index; null and empty
  // ones are skipped.
  std::string name_conflict_(size_t index, const SlotConfig &slot, const std::vector<const SlotConfig *> &others) const;
  bool is_ours_(const EntityBase *entity) const;
  void set_error_(size_t index, const std::string &error);
  const char *file_error_(SlotFile::Status status) const;

  mqtt_config::MqttConfig *config_{nullptr};
  filesystem_storage_abstract::FilesystemStorageAbstract *storage_{nullptr};
  std::string folder_{"mqtt"};
  uint8_t max_slots_{8};
  std::vector<std::string> units_;
  std::vector<uint8_t> unit_indices_;
  std::string reserved_prefix_;
  uint8_t reserved_count_{0};
  std::string reserved_binary_prefix_;
  uint8_t reserved_binary_count_{0};
#ifdef USE_WEBSERVER_SORTING
  web_server::WebServer *web_server_{nullptr};
  uint64_t sorting_group_{0};
  float sorting_weight_{50};
#endif

  std::vector<SlotConfig> active_;  // what this boot was set up from
  std::vector<SlotConfig> saved_;   // what the file holds now, as the next boot would run it
  std::vector<Running> running_;
  bool suspended_{false};
  bool newer_file_{false};   // this boot found newer firmware's file and runs nothing
  std::string boot_notice_;  // a file renamed to .bad this boot, until a save
  Seen seen_;
  SlotFile::Status file_status_{SlotFile::Status::MISSING};  // what the last look found
  bool short_of_memory_{false};                              // the last read was put off for it
  uint32_t check_interval_ms_{30000};

  // Of the running slots, each once, in slot order. The client's entries point at these, so
  // setup() fills it once and nothing resizes it after.
  std::vector<std::string> topics_;
  std::atomic<bool> pending_any_{false};
  std::atomic<size_t> answer_excess_{0};   // count_answer_strings_()
  std::atomic<size_t> answer_longest_{0};  // count_answer_strings_()
};

extern MqttSubscriptions *global_mqtt_subscriptions;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::mqtt_subscriptions
