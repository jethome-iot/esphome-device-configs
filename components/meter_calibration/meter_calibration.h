#pragma once

#include <string>

#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/components/jethome_board_info/jethome_board_info.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "meter_cal.h"

namespace esphome::meter_calibration {

/// The factory calibration of a meter's measuring board: meter.cal in the JEEFS filesystem of the
/// board's EEPROM, read once at boot and written to the atm90e32. Without a usable record the
/// meter runs on the calibration its YAML sets, and the reason is logged once. See README.md.
class MeterCalibration : public Component {
 public:
  void setup() override;
  void dump_config() override;
  // After jethome_board_info has read the header (DATA - 1), before meter_settings puts the user's
  // transformers over the calibration (DATA - 3).
  float get_setup_priority() const override { return setup_priority::DATA - 2.0f; }

  void set_meter(atm90e32::ATM90E32Component *meter) { this->meter_ = meter; }
  void set_board_info(jethome_board_info::JetHomeBoardInfo *board) { this->board_ = board; }
  /// A record for another board model is foreign.
  void set_board_model(const char *model) { this->board_model_ = model; }
  void set_line_frequency(int hz) { this->line_frequency_ = hz; }

  Outcome get_outcome() const { return this->outcome_; }
  /// The meter runs the record.
  bool is_applied() const { return this->applied_; }
  /// The record went to the chip, all of it read back or not: false only when the meter refused it
  /// and runs the configured calibration.
  bool is_written() const { return this->written_; }
  /// The record read; meaningful when the outcome is OK.
  const MeterCal &get_record() const { return this->record_; }

  /// What the record writes to the meter.
  static atm90e32::ATM90E32Component::BoardCalibration board_calibration(const MeterCal &record);

 protected:
  Outcome read_(std::string &reason);
  void apply_();
  /// The buffer meter.cal is read into; empty when the heap has no room for it.
  virtual RAMUniquePtr<uint8_t[]> file_buffer_();

  atm90e32::ATM90E32Component *meter_{nullptr};
  jethome_board_info::JetHomeBoardInfo *board_{nullptr};
  std::string board_model_;
  int line_frequency_{50};
  Outcome outcome_{Outcome::NO_RECORD};
  std::string reason_;
  MeterCal record_;
  bool applied_{false};
  bool written_{false};
};

}  // namespace esphome::meter_calibration
