#include "settings_base_json.h"
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace esphome::config_json {

static const char *const TAG = "config_json.base";
static const long MAX_FILE_BYTES = 65536;

bool SettingsBaseJson::load_from_file(filesystem_storage_abstract::FilesystemStorageAbstract *storage,
                                      const std::string &dir_path) {
  if (storage == nullptr) {
    ESP_LOGE(TAG, "Storage backend is null");
    return false;
  }
  std::string full_path = storage->get_base_path() + "/" + dir_path + "/" + this->get_key() + ".json";

  FILE *file = fopen(full_path.c_str(), "r");
  if (file == nullptr) {
    // A file that is there but will not open is not an empty start: a save would replace it.
    if (errno != ENOENT) {
      ESP_LOGE(TAG, "Cannot open '%s': %s", full_path.c_str(), strerror(errno));
      return false;
    }
    ESP_LOGD(TAG, "File '%s' does not exist, starting with empty settings", full_path.c_str());
    return true;
  }

  fseek(file, 0, SEEK_END);
  const long file_size = ftell(file);
  fseek(file, 0, SEEK_SET);
  if (file_size <= 0 || file_size > MAX_FILE_BYTES) {
    ESP_LOGW(TAG, "Invalid file size: %ld bytes in '%s'", file_size, full_path.c_str());
    fclose(file);
    return false;
  }

  // A string's resize aborts the firmware on ESP-IDF when the heap cannot spare the file, and at
  // boot that is a reboot loop. A file that does not fit is a load that failed instead, which the
  // keeper leaves on disk as it is.
  auto json_data = this->read_buffer_(static_cast<size_t>(file_size));
  if (json_data == nullptr) {
    ESP_LOGE(TAG, "No room to read '%s' (%ld bytes)", full_path.c_str(), file_size);
    fclose(file);
    return false;
  }
  const size_t read_size = fread(json_data.get(), 1, file_size, file);
  fclose(file);
  if (read_size != static_cast<size_t>(file_size)) {
    ESP_LOGE(TAG, "Failed to read file '%s' completely", full_path.c_str());
    return false;
  }

  JsonDocument doc = json::parse_json(json_data.get(), read_size);
  if (doc.overflowed() || doc.isNull() || !doc.is<JsonObject>()) {
    ESP_LOGE(TAG, "Failed to parse JSON from '%s'", full_path.c_str());
    return false;
  }

  JsonObject root = doc.as<JsonObject>();
  const uint32_t version = root["version"] | SETTINGS_FILE_VERSION;
  if (!this->parse_json(root, version)) {
    ESP_LOGE(TAG, "Failed to parse %s settings from '%s'", this->get_key(), full_path.c_str());
    return false;
  }
  ESP_LOGI(TAG, "Loaded %s settings from '%s' (version %u)", this->get_key(), full_path.c_str(),
           static_cast<unsigned>(version));
  return true;
}

RAMUniquePtr<uint8_t[]> SettingsBaseJson::read_buffer_(size_t size) {
  return RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::PREFER_INTERNAL).make_unique_array_for_overwrite(size);
}

bool SettingsBaseJson::save_to_file(filesystem_storage_abstract::FilesystemStorageAbstract *storage,
                                    const std::string &dir_path) {
  if (storage == nullptr) {
    ESP_LOGE(TAG, "Storage backend is null");
    return false;
  }
  std::string full_path = storage->get_base_path() + "/" + dir_path + "/" + this->get_key() + ".json";

  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  root["version"] = SETTINGS_FILE_VERSION;
  this->write_json(root, SETTINGS_FILE_VERSION);
  // Out of memory while building: serializeJson() would still emit a truncated document.
  if (doc.overflowed()) {
    ESP_LOGE(TAG, "Out of memory building %s settings; not saved", this->get_key());
    return false;
  }
  std::string json_data;
  serializeJson(doc, json_data);
  // What load_from_file() would refuse must not replace a file it accepts; the type stays dirty.
  if (json_data.length() > static_cast<size_t>(MAX_FILE_BYTES)) {
    ESP_LOGE(TAG, "%s settings are %u bytes, over the %ld byte limit; not saved", this->get_key(),
             static_cast<unsigned>(json_data.length()), MAX_FILE_BYTES);
    return false;
  }

  // Into a sibling file first, so a power cut mid-write leaves the last good copy in place.
  const std::string tmp_path = full_path + ".tmp";
  FILE *file = fopen(tmp_path.c_str(), "w");
  if (file == nullptr) {
    ESP_LOGE(TAG, "Failed to open '%s' for writing", tmp_path.c_str());
    return false;
  }
  const size_t written = fwrite(json_data.c_str(), 1, json_data.length(), file);
  const bool closed = fclose(file) == 0;
  if (written != json_data.length() || !closed) {
    ESP_LOGE(TAG, "Failed to write complete data to '%s'", tmp_path.c_str());
    remove(tmp_path.c_str());
    return false;
  }
  if (rename(tmp_path.c_str(), full_path.c_str()) != 0) {
    ESP_LOGE(TAG, "Failed to rename '%s' over '%s'", tmp_path.c_str(), full_path.c_str());
    remove(tmp_path.c_str());
    return false;
  }

  ESP_LOGD(TAG, "Saved %s settings to '%s' (%u bytes)", this->get_key(), full_path.c_str(),
           static_cast<unsigned>(json_data.length()));
  this->clear_dirty();
  return true;
}

}  // namespace esphome::config_json
