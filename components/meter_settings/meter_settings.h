#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/components/config_json/config_json.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/core/component.h"
#include "meter_file.h"

namespace esphome::meter_settings {

class MeterSettings;

enum class NumberField : uint8_t { TURNS, PHASE_SHIFT };

/// A phase's turns or phase shift, for Home Assistant.
class MeterNumber : public number::Number {
 public:
  MeterNumber(MeterSettings *parent, uint8_t phase, NumberField field)
      : parent_(parent), phase_(phase), field_(field) {}

 protected:
  void control(float value) override;

  MeterSettings *parent_;
  uint8_t phase_;
  NumberField field_;
};

/// A phase's PGA, for Home Assistant: auto, 1x, 2x or 4x.
class MeterSelect : public select::Select {
 public:
  MeterSelect(MeterSettings *parent, uint8_t phase);

 protected:
  void control(size_t index) override;

  MeterSettings *parent_;
  uint8_t phase_;
};

/// The current transformers of an atm90e32 as the user set them, kept in meter.json in the
/// config_json keeper's folder and written to the chip. The keeper only lends its folder: the file is
/// no settings type of its, so the entity settings neither list nor reset it. See README.md.
///
/// Everything here runs on the loop task; a web handler hands its calls over.
class MeterSettings : public Component {
 public:
  void setup() override;
  void dump_config() override;
  // After the keeper has mounted its folder (HARDWARE + 5) and meter_calibration has written the
  // board's factory calibration (DATA - 2), which a transformer's gain derives from.
  float get_setup_priority() const override { return setup_priority::DATA - 3.0f; }

  void set_meter(atm90e32::ATM90E32Component *meter) { this->meter_ = meter; }
  /// The keeper whose folder holds meter.json.
  void set_keeper(config_json::ConfigJsonKeeper *keeper) { this->keeper_ = keeper; }
  void set_line_frequency(int hz) { this->line_frequency_ = hz; }
  void set_turns_number(uint8_t phase, number::Number *number) { this->entities_[phase].turns = number; }
  void set_phase_shift_number(uint8_t phase, number::Number *number) { this->entities_[phase].phase_shift = number; }
  void set_pga_select(uint8_t phase, select::Select *select) { this->entities_[phase].pga = select; }

  struct Setting {
    float turns;
    float phase_shift;
    uint8_t pga;
  };
  /// The meter has a current transformer on the phase.
  bool has_phase(uint8_t phase) const { return phase < PHASES && this->has_[phase]; }
  /// The phase's transformer as the YAML set it.
  Setting defaults(uint8_t phase) const { return this->defaults_[phase]; }
  /// The phase's transformer as set: the record over the YAML values. active() says what runs.
  Setting setting(uint8_t phase) const;
  /// What the meter runs on the phase now: the setting, unless the chip did not take a record kept
  /// at boot or the meter's set_current_transformer action wrote it since. Without a working meter,
  /// the YAML values.
  Setting active(uint8_t phase) const;
  /// The phase has a record: the one meter.json loaded, or a change since, kept or not.
  bool stored(uint8_t phase) const { return !this->file_.record(phase).empty(); }
  /// The chip runs the phase's record, or it has none. False only for a record kept at boot that
  /// the chip did not take, or while the meter failed its setup.
  bool applied(uint8_t phase) const { return phase < PHASES && this->applied_[phase]; }
  /// The most PhiX can shift a phase, in degrees at the line frequency: 255 cycles of 2.048 MHz.
  float max_phase_shift() const { return 255.0f * 360.0f * this->line_frequency_ / 2.048e6f; }
  /// The keeper's folder can be written.
  bool can_save() const { return this->keeper_ != nullptr && this->keeper_->can_save(); }
  /// meter.json loaded whole at boot, or there was none. One that did not load, or held what this
  /// firmware does not read, waits for a person to fix it: a write would drop what it holds.
  bool file_loaded() const { return this->file_loaded_; }

  /// How a change or a reset ended. Anything but OK leaves the record and the file as they were,
  /// except a FAILED for a file that was not written: the chip then runs the change and the record
  /// holds it until the next reboot or the next save that succeeds. A FAILED write whose restore
  /// did not read back either can leave the chip holding part of each.
  enum class Result : uint8_t {
    OK,
    /// The request's: a phase without a transformer, a field out of range, or a setting the chip
    /// cannot run.
    REFUSED,
    /// meter.json is there but did not load whole at boot.
    UNAVAILABLE,
    /// The device's: the meter failed its setup, the chip did not read the write back, or the file
    /// was not written.
    FAILED,
  };
  /// Checks the fields set in @p update and puts them over the phase's record, or over the values
  /// that run when the chip does not run the record: the chip is written, then, once it took it, the
  /// record and the file. Without storage the change lasts until the next reboot. @p error says why
  /// it did not.
  Result change(uint8_t phase, const PhaseRecord &update, std::string *error = nullptr);
  /// Writes the phase's YAML values to the chip and, once it took them, drops the record and writes
  /// the file.
  Result reset(uint8_t phase, std::string *error = nullptr);

 protected:
  friend class MeterNumber;
  friend class MeterSelect;

  void load_();
  /// Writes @p next to the meter; on a failure puts back what the meter ran, if anything was written.
  bool write_(uint8_t phase, const Setting &next);
  // Seam: the tests make a write fail.
  virtual bool save_file_();
  /// The record put in force: checked against the meter, written to the chip, then to the file.
  Result commit_(uint8_t phase, const PhaseRecord &record, std::string *error);
  Setting merge_(uint8_t phase, const PhaseRecord &record) const;
  void publish_(uint8_t phase);
  void control_number_(uint8_t phase, NumberField field, float value);
  void control_pga_(uint8_t phase, size_t index);

  atm90e32::ATM90E32Component *meter_{nullptr};
  config_json::ConfigJsonKeeper *keeper_{nullptr};
  MeterFile file_;
  bool file_loaded_{true};
  /// A write of meter.json failed: the table holds changes the file does not.
  bool file_behind_{false};
  std::array<bool, PHASES> applied_{true, true, true};
  int line_frequency_{50};
  std::array<bool, PHASES> has_{};
  std::array<Setting, PHASES> defaults_{};
  struct Entities {
    number::Number *turns{nullptr};
    number::Number *phase_shift{nullptr};
    select::Select *pga{nullptr};
  };
  std::array<Entities, PHASES> entities_{};
};

}  // namespace esphome::meter_settings
