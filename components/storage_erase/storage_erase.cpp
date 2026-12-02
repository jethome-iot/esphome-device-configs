#include "storage_erase.h"
#include <cinttypes>
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::storage_erase {

static const char *const TAG = "storage_erase";

void StorageEraseSwitch::setup() {
  // Never restored: whatever the last run left, a boot starts without a request.
  this->publish_state(false);
#ifdef USE_OTA_STATE_LISTENER
  ota::get_global_ota_callback()->add_global_state_listener(this);
#endif
}

void StorageEraseSwitch::dump_config() {
  LOG_SWITCH("", "Storage erase", this);
  ESP_LOGCONFIG(TAG, "  Partition: %s", this->target_.c_str());
}

void StorageEraseSwitch::on_ota_state(ota::OTAState state) {
  if (state != ota::OTA_COMPLETED || !this->state || this->armed_ || !this->eraser_)
    return;
  this->armed_ = true;
  // The file API takes no new request from here on; the shutdown flushes and a request already
  // running finish before the erase.
  if (this->releaser_)
    this->releaser_();
  ESP_LOGW(TAG, "'%s' released; erasing it at the reboot into the new firmware", this->target_.c_str());
  this->publish_state(false);
}

void StorageEraseSwitch::on_powerdown() {
  if (!this->armed_)
    return;
  this->armed_ = false;
  // A file request already running when the volume was released, a copy say, would otherwise
  // write on into the erased region; stopping the server waits for it to finish.
  if (this->quiesce_)
    this->quiesce_();
  const uint32_t start = millis();
  const EraseOutcome result = this->eraser_();
  const uint32_t elapsed = millis() - start;
  if (result.ok) {
    ESP_LOGW(TAG, "Erased '%s': %zu bytes in %" PRIu32 " ms", this->target_.c_str(), result.bytes, elapsed);
  } else {
    ESP_LOGE(TAG, "Erasing '%s' stopped after %zu bytes in %" PRIu32 " ms: %s", this->target_.c_str(), result.bytes,
             elapsed, result.error != nullptr ? result.error : "unknown error");
  }
}

}  // namespace esphome::storage_erase
