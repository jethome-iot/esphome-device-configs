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
/// config_json keeper's folder and written to the chip. See README.md.
///
/// Everything here runs on the loop task; a web handler hands its calls over.
class MeterSettings : public Component {
 public:
  void setup() override;
  void dump_config() override;
  // After the keeper loaded meter.json (HARDWARE + 5); the meter set up long before, at IO.
  float get_setup_priority() const override { return setup_priority::HARDWARE + 4.0f; }

  void set_meter(atm90e32::ATM90E32Component *meter) { this->meter_ = meter; }
  /// Hands the keeper meter.json, which it loads at its setup and saves after a change.
  void set_keeper(config_json::ConfigJsonKeeper *keeper);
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
  /// The phase's transformer as it is in force: the record over the YAML values.
  Setting setting(uint8_t phase) const;
  /// What the meter runs on the phase now: the setting, unless a write the chip refused left it on
  /// another. Without a working meter, the setting.
  Setting active(uint8_t phase) const;
  /// The phase has a record in meter.json.
  bool stored(uint8_t phase) const { return !this->file_.record(phase).empty(); }
  /// The most PhiX can shift a phase, in degrees at the line frequency: 255 cycles of 2.048 MHz.
  float max_phase_shift() const { return 255.0f * 360.0f * this->line_frequency_ / 2.048e6f; }
  /// A change made now survives a reboot.
  bool can_save() const { return this->keeper_ != nullptr && this->keeper_->can_save(); }

  /// Checks the fields set in @p update, writes the phase's transformer to the meter, and only
  /// once the meter took it stores them over the phase's record and saves the file. False, with
  /// the record and the chip as they were, for a phase without a transformer, a field out of range
  /// or a setting the meter refuses; @p error then says why.
  bool change(uint8_t phase, const PhaseRecord &update, std::string *error = nullptr);
  /// Drops the phase's record and writes its YAML values to the meter. False for a phase without
  /// a transformer, or when the meter does not take them; the record is gone either way.
  bool reset(uint8_t phase, std::string *error = nullptr);

 protected:
  friend class MeterNumber;
  friend class MeterSelect;

  /// Writes @p next to the meter; on a failure puts back what the meter ran, if anything was written.
  bool write_(uint8_t phase, const Setting &next);
  Setting merge_(uint8_t phase, const PhaseRecord &record) const;
  void publish_(uint8_t phase);
  void control_number_(uint8_t phase, NumberField field, float value);
  void control_pga_(uint8_t phase, size_t index);

  atm90e32::ATM90E32Component *meter_{nullptr};
  config_json::ConfigJsonKeeper *keeper_{nullptr};
  MeterFile file_;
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
