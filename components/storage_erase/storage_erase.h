#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include "esphome/components/ota/ota_backend.h"
#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"

namespace esphome::storage_erase {

struct EraseOutcome {
  bool ok{false};
  size_t bytes{0};
  const char *error{nullptr};
};

// On while the next successful OTA update is to erase the storage's partition, so the firmware
// that boots next finds it blank. It stays on until turned off or the next boot, and goes off
// once it has fired: a boot never starts with it on.
class StorageEraseSwitch : public switch_::Switch,
                           public Component
#ifdef USE_OTA_STATE_LISTENER
    ,
                           public ota::OTAGlobalStateListener
#endif
{
 public:
  void setup() override;
  void dump_config() override;
  // After the storage, which mounts at HARDWARE + 10.
  float get_setup_priority() const override { return setup_priority::DATA; }

  // The storage's partition, the call that stops it being used and the one that erases it, bound
  // by codegen.
  void set_target(const std::string &target) { this->target_ = target; }
  void set_releaser(std::function<void()> releaser) { this->releaser_ = std::move(releaser); }
  void set_eraser(std::function<EraseOutcome()> eraser) { this->eraser_ = std::move(eraser); }
  // Stops what can still be writing files on another task, waiting for it: the web server, whose
  // file API copies and writes on its own task. Bound by codegen where there is one.
  void set_quiesce(std::function<void()> quiesce) { this->quiesce_ = std::move(quiesce); }

  // The last hook before the restart, after every on_shutdown() has flushed what it held: the
  // erase goes here so that nothing writes the region after it.
  void on_powerdown() override;

#ifdef USE_OTA_STATE_LISTENER
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *component) override {
    this->on_ota_state(state);
  }
#endif
  // Every OTA path reports here, on the loop task, after the new image is written and set to
  // boot and before the reboot. Only OTA_COMPLETED with the switch on arms the erase.
  void on_ota_state(ota::OTAState state);

 protected:
  void write_state(bool state) override { this->publish_state(state); }

  std::string target_;
  std::function<void()> releaser_;
  std::function<EraseOutcome()> eraser_;
  std::function<void()> quiesce_;
  // Set by a completed update with the switch on; the reboot after it erases.
  bool armed_{false};
};

}  // namespace esphome::storage_erase
