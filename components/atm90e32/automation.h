#pragma once

// JetHome: the atm90e32.set_calibration action, which writes one phase's gains and calibration
// registers at run time through ATM90E32Component::apply_phase_calibration() (#383).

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

}  // namespace esphome::atm90e32
