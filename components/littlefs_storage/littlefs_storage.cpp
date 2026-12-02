#include "littlefs_storage.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <esp_littlefs.h>
#include <esp_partition.h>
#include <algorithm>
#include <nvs.h>
#include <nvs_flash.h>

namespace esphome::littlefs_storage {

static const char *const TAG = "littlefs_storage";

// Not ESPHome's "esphome" namespace: the record is written after the preferences erase.
static const char *const NVS_NAMESPACE = "littlefs";
static const char *const NVS_KEY_WIPE = "wipe";

void LittleFSStorage::setup() {
  const WipeRequest requested = this->format_requested_();
  if (requested == WipeRequest::UNKNOWN) {
    // Not the same as no request: one may be standing, and mounting on it would serve the
    // files a reset promised to erase, on a device that came up on its factory credentials —
    // the preferences it reset live in the NVS that just failed to answer.
    ESP_LOGE(TAG, "Leaving '%s' unmounted until a boot can read the wipe record", this->partition_label_.c_str());
    this->mark_failed(LOG_STR("The factory reset record could not be read"));
    return;
  }
  // Before the mount: nothing has set up yet, so nothing can hold a file on what this erases.
  if (requested == WipeRequest::PENDING) {
    ESP_LOGI(TAG, "Wiping '%s' as the factory reset asked", this->partition_label_.c_str());
    esp_err_t err = esp_littlefs_format(this->partition_label_.c_str());
    if (err != ESP_OK) {
      // Mounting now would serve the files the reset promised to erase, on a device that came
      // up on its factory credentials. The request stays recorded, so the next boot retries.
      ESP_LOGE(TAG, "Wipe failed, leaving '%s' unmounted until a boot manages it: %s", this->partition_label_.c_str(),
               esp_err_to_name(err));
      this->mark_failed(LOG_STR("The factory reset could not wipe the storage"));
      return;
    }
    if (!this->clear_format_request_()) {
      // Mounting now would take the files the user writes during this boot and erase them at
      // the next, which still finds the request standing — and say nothing either time. The
      // partition is already empty, so a boot that manages to clear the record loses nothing.
      ESP_LOGE(TAG, "Wipe recorded as still pending, leaving '%s' unmounted until a boot clears it",
               this->partition_label_.c_str());
      this->mark_failed(LOG_STR("The factory reset could not clear its own record"));
      return;
    }
  }

  esp_vfs_littlefs_conf_t conf = {};
  conf.base_path = this->base_path_.c_str();
  conf.partition_label = this->partition_label_.c_str();
  conf.format_if_mount_failed = this->format_if_mount_failed_;
  conf.dont_mount = false;

  esp_err_t ret = esp_vfs_littlefs_register(&conf);
  if (ret != ESP_OK) {
    if (ret == ESP_ERR_NOT_FOUND) {
      ESP_LOGE(TAG, "Partition '%s' not found", this->partition_label_.c_str());
      this->mark_failed(LOG_STR("Storage partition not found"));
    } else {
      ESP_LOGE(TAG, "Mount failed: %s", esp_err_to_name(ret));
      this->mark_failed(LOG_STR("The storage partition could not be mounted"));
    }
    return;
  }
  this->mounted_ = true;
}

void LittleFSStorage::dump_config() {
  ESP_LOGCONFIG(TAG, "LittleFS Storage:");
  ESP_LOGCONFIG(TAG, "  Partition: %s", this->partition_label_.c_str());
  ESP_LOGCONFIG(TAG, "  Mount path: %s", this->base_path_.c_str());
  ESP_LOGCONFIG(TAG, "  Format on mount fail: %s", YESNO(this->format_if_mount_failed_));
  ESP_LOGCONFIG(TAG, "  Mounted: %s", YESNO(this->mounted_));
  auto info = this->get_storage_info();
  if (info.valid) {
    ESP_LOGCONFIG(TAG, "  Used: %u / %u bytes", static_cast<unsigned>(info.used_bytes),
                  static_cast<unsigned>(info.total_bytes));
  }
}

bool LittleFSStorage::request_format() {
  if (this->released_) {
    ESP_LOGE(TAG, "'%s' was released for erasing; nothing to wipe", this->partition_label_.c_str());
    return false;
  }
  esp_err_t err = this->record_format_request_();
  if (err == ESP_OK)
    return true;

  // An unrecorded request is never retried, and the caller reboots in a moment into a device
  // whose credentials went with the preferences: wipe here instead, slow as it is. The library
  // formats the live mount unlocked and frees every open file struct without closing it, so a
  // file another task holds at this instant is a crash, not an EBADF. Tolerable only because
  // the wipe itself still happens and the caller reboots either way.
  ESP_LOGE(TAG, "Cannot record the wipe (%s); wiping '%s' now", esp_err_to_name(err), this->partition_label_.c_str());
  err = esp_littlefs_format(this->partition_label_.c_str());
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Wipe failed, '%s' is left as it was: %s", this->partition_label_.c_str(), esp_err_to_name(err));
    return false;
  }
  ESP_LOGI(TAG, "Wiped '%s'", this->partition_label_.c_str());
  return true;
}

esp_err_t LittleFSStorage::record_format_request_() {
  // reset() deinitialises NVS on its way out; init is a no-op when it is already up.
  esp_err_t err = nvs_flash_init();
  if (err != ESP_OK)
    return err;
  nvs_handle_t handle;
  err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
  if (err != ESP_OK)
    return err;
  err = nvs_set_u8(handle, NVS_KEY_WIPE, 1);
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  return err;
}

WipeRequest LittleFSStorage::format_requested_() {
  esp_err_t err = nvs_flash_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Cannot reach NVS to read the wipe record: %s", esp_err_to_name(err));
    return WipeRequest::UNKNOWN;
  }
  nvs_handle_t handle;
  err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
  // Only a wipe request ever writes this namespace, so on a device that never asked for one
  // there is nothing to open. That is the answer, not a fault.
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return WipeRequest::NONE;
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Cannot open the wipe record: %s", esp_err_to_name(err));
    return WipeRequest::UNKNOWN;
  }
  uint8_t pending = 0;
  err = nvs_get_u8(handle, NVS_KEY_WIPE, &pending);
  nvs_close(handle);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return WipeRequest::NONE;
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Cannot read the wipe record: %s", esp_err_to_name(err));
    return WipeRequest::UNKNOWN;
  }
  return pending != 0 ? WipeRequest::PENDING : WipeRequest::NONE;
}

bool LittleFSStorage::clear_format_request_() {
  nvs_handle_t handle;
  esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Cannot clear the wipe record: %s", esp_err_to_name(err));
    return false;
  }
  err = nvs_erase_key(handle, NVS_KEY_WIPE);
  // Gone is the state this asks for, however it got there.
  if (err == ESP_ERR_NVS_NOT_FOUND)
    err = ESP_OK;
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  if (err != ESP_OK) {
    // Left standing, it would wipe the partition at every boot.
    ESP_LOGE(TAG, "Cannot clear the wipe record: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

EraseResult LittleFSStorage::release_and_erase() {
  // The erase unit of the flash: one feed of the watchdog per block keeps a 4 MB erase, tens of
  // seconds on the loop task, from reading as a hang.
  static constexpr size_t ERASE_BLOCK = 64 * 1024;

  EraseResult result;
  this->released_ = true;
  if (this->mounted_) {
    // Unregistered, every path below the mount fails to open: a write from here on cannot put a
    // volume back into the region the next firmware is to find erased.
    esp_err_t err = esp_vfs_littlefs_unregister(this->partition_label_.c_str());
    if (err != ESP_OK)
      ESP_LOGW(TAG, "Unmounting '%s' failed: %s", this->partition_label_.c_str(), esp_err_to_name(err));
    this->mounted_ = false;
  }

  const esp_partition_t *partition =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, this->partition_label_.c_str());
  if (partition == nullptr) {
    result.error = "partition not found";
    return result;
  }
  const size_t size = partition->size;
  for (size_t offset = 0; offset < size; offset += ERASE_BLOCK) {
    const size_t length = std::min<size_t>(ERASE_BLOCK, size - offset);
    esp_err_t err = esp_partition_erase_range(partition, offset, length);
    if (err != ESP_OK) {
      result.error = esp_err_to_name(err);
      return result;
    }
    result.bytes = offset + length;
    App.feed_wdt();
  }
  result.ok = true;
  return result;
}

filesystem_storage_abstract::StorageInfo LittleFSStorage::get_storage_info() const {
  filesystem_storage_abstract::StorageInfo info;
  if (!this->mounted_)
    return info;
  size_t total = 0, used = 0;
  if (esp_littlefs_info(this->partition_label_.c_str(), &total, &used) == ESP_OK) {
    info.total_bytes = total;
    info.used_bytes = used;
    info.free_bytes = total - used;
    info.valid = true;
  }
  return info;
}

}  // namespace esphome::littlefs_storage
