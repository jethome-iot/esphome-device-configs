#pragma once

#include <esp_err.h>
#include <atomic>
#include <cstdint>
#include <string>
#include "esphome/components/filesystem_storage_abstract/filesystem_storage_abstract.h"
#include "esphome/core/component.h"

namespace esphome::littlefs_storage {

/// What the NVS record says. Three outcomes, not two: a record that cannot be read is not the
/// same answer as one that says no wipe was asked for.
enum class WipeRequest : uint8_t { NONE, PENDING, UNKNOWN };

struct EraseResult {
  bool ok{false};
  // How far the erase got: the whole partition on success.
  size_t bytes{0};
  // Why it stopped, when it did.
  const char *error{nullptr};
};

class LittleFSStorage : public filesystem_storage_abstract::FilesystemStorageAbstract {
 public:
  void setup() override;
  void dump_config() override;
  // Before every component that stores files.
  float get_setup_priority() const override { return setup_priority::HARDWARE + 10.0f; }

  void set_partition_label(const std::string &label) { this->partition_label_ = label; }
  void set_base_path(const std::string &path) { this->base_path_ = path; }
  void set_format_if_mount_failed(bool format) { this->format_if_mount_failed_ = format; }

  // Wipes the partition at the next boot, or right away when the request cannot be recorded.
  // Call after global_preferences->reset(): it erases NVS.
  bool request_format() override;

  // Stops serving the volume for the rest of the run and refuses every later wipe: the file API
  // asks is_mounted() before each request. The VFS stays registered, since unregistering frees what
  // an operation already running on the web server's task still holds; writers that flush at
  // shutdown still reach it. Whoever erases afterwards stops those first.
  void release();
  // Releases the volume, then erases the whole partition for the firmware that boots next. Main
  // loop only, as the last thing before a reboot, so nothing writes the region afterwards.
  EraseResult erase_partition();
  const std::string &get_partition_label() const { return this->partition_label_; }

  bool is_mounted() const override { return this->mounted_; }
  const std::string &get_base_path() const override { return this->base_path_; }
  const char *get_filesystem_type() const override { return "LittleFS"; }
  filesystem_storage_abstract::StorageInfo get_storage_info() const override;

 protected:
  // The NVS record a requested wipe leaves behind, cleared only once the format succeeded:
  // an interrupted wipe retries at the next boot.
  esp_err_t record_format_request_();
  /// NONE only when NVS answered that there is no request: an unreadable record is UNKNOWN,
  /// because a standing one would otherwise read as no request at all.
  WipeRequest format_requested_();
  /// False when the record still stands, in which case a mount would take data the next boot
  /// erases. Erasing a key that is not there counts as cleared.
  bool clear_format_request_();

  std::string partition_label_;
  std::string base_path_;
  bool format_if_mount_failed_{true};
  // Read by the file API on the web server's task too.
  std::atomic<bool> mounted_{false};
  // Given up by release(): nothing mounts or wipes it again in this run.
  bool released_{false};
};

}  // namespace esphome::littlefs_storage
