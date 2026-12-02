#pragma once

// JetHome: the run-time actions this copy adds (#383): atm90e32.set_calibration, which writes one
// phase's gains and calibration registers through apply_phase_calibration(), and
// atm90e32.set_current_transformer, which goes through apply_current_transformer().

#include "atm90e32.h"
#include "esphome/core/automation.h"

namespace esphome::atm90e32 {

template<typename... Ts> class SetCalibrationAction : public Action<Ts...>, public Parented<ATM90E32Component> {
 public:
  void set_phase(uint8_t phase) { this->phase_ = phase; }
  TEMPLATABLE_VALUE(uint16_t, gain_voltage)
  TEMPLATABLE_VALUE(uint16_t, gain_ct)
  TEMPLATABLE_VALUE(uint8_t, gain_pga)
  TEMPLATABLE_VALUE(float, phase_compensation)
  TEMPLATABLE_VALUE(int16_t, gain_energy)
  TEMPLATABLE_VALUE(int16_t, offset_fundamental_power)
  TEMPLATABLE_VALUE(int16_t, gain_fundamental_power)

  void play(const Ts &...x) override {
    ATM90E32Component::JetHomeCalibrationUpdate update;
    if (this->gain_voltage_.has_value())
      update.voltage_gain = this->gain_voltage_.value(x...);
    if (this->gain_ct_.has_value())
      update.current_gain = this->gain_ct_.value(x...);
    if (this->gain_pga_.has_value())
      update.pga = this->gain_pga_.value(x...);
    if (this->phase_compensation_.has_value())
      update.phase_degrees = this->phase_compensation_.value(x...);
    if (this->gain_energy_.has_value())
      update.energy_gain = this->gain_energy_.value(x...);
    if (this->offset_fundamental_power_.has_value())
      update.fundamental_power_offset = this->offset_fundamental_power_.value(x...);
    if (this->gain_fundamental_power_.has_value())
      update.fundamental_power_gain = this->gain_fundamental_power_.value(x...);
    this->parent_->apply_phase_calibration(this->phase_, update);
  }

 protected:
  uint8_t phase_{0};
};

// PGA is a code (0-2) or ATM90E32Component::PGA_AUTO; a field left empty keeps the current value.
template<typename... Ts> class SetCurrentTransformerAction : public Action<Ts...>, public Parented<ATM90E32Component> {
 public:
  void set_phase(uint8_t phase) { this->phase_ = phase; }
  TEMPLATABLE_VALUE(float, turns)
  TEMPLATABLE_VALUE(float, phase_shift)
  TEMPLATABLE_VALUE(uint8_t, pga)

  void play(const Ts &...x) override {
    const auto current = this->parent_->get_current_transformer(this->phase_);
    const float turns = this->turns_.has_value() ? this->turns_.value(x...) : current.turns;
    const float shift = this->phase_shift_.has_value() ? this->phase_shift_.value(x...) : current.phase_shift;
    const uint8_t pga = this->pga_.has_value() ? this->pga_.value(x...) : current.pga;
    this->parent_->apply_current_transformer(this->phase_, turns, shift, pga);
  }

 protected:
  uint8_t phase_{0};
};

}  // namespace esphome::atm90e32
