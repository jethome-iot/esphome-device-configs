// JetHome: what this copy adds to upstream's atm90e32 (#382, #383). Upstream's own code stays in
// atm90e32.cpp; scaling follows the datasheet, Atmel-46003, sections 5.5 and 5.6.

#include "atm90e32.h"

#include <cstdint>
#include <cstdlib>

namespace esphome::atm90e32 {

// One count of an energy register is 0.01 CF; at upstream's meter constant of 3200 imp/kWh
// (PLconst 0861C468H) that is 10/3200 Wh, the scale upstream's active energy uses.
static constexpr float ENERGY_WH_PER_COUNT = 10.0f / 3200.0f;
// Mean power registers: 32-bit two's complement, 0.00032 W (var, VA) per count (Table-13, -14).
static constexpr float POWER_PER_COUNT = 0.00032f;

float ATM90E32Component::accumulate_energy_(uint16_t a_register, uint32_t &total) {
  // The register clears when read, so each read is the energy since the last one.
  const uint16_t val = this->read16_(a_register);
  if (UINT32_MAX - total > val) {
    total += val;
  } else {
    total = val;
  }
  return total * ENERGY_WH_PER_COUNT;
}

void ATM90E32Component::update_jethome_phase_(uint8_t phase) {
  auto &jh = this->jh_phase_[phase];

  if (jh.voltage_phase_angle_sensor != nullptr) {
    // UangleX (FDH-FFH): 0.1 degree, 0-360, phase A always 0. Shown as upstream's phase angle is,
    // within +-180, so phase B of an ABC sequence reads -120.
    float angle = this->read16_(ATM90E32_REGISTER_UANGLEA + phase) / 10.0f;
    jh.voltage_phase_angle_sensor->publish_state(angle > 180.0f ? angle - 360.0f : angle);
  }

  if (jh.peak_voltage_sensor != nullptr) {
    // UPeakX (F1H-F3H), p. 71: UPeak = register * Ugain / (100 * 2^13), with the gain in effect.
    const int16_t raw = static_cast<int16_t>(this->read16_(ATM90E32_REGISTER_UPEAKA + phase));
    const float gain = this->gain_phase_[phase].voltage_gain;
    jh.peak_voltage_sensor->publish_state(std::abs(raw) * gain / (100.0f * 8192.0f));
  }

  if (jh.fundamental_power_sensor != nullptr) {
    const int val = this->read32_(ATM90E32_REGISTER_PMEANAF + phase, ATM90E32_REGISTER_PMEANAFLSB + phase);
    jh.fundamental_power_sensor->publish_state(val * POWER_PER_COUNT);
  }

  if (jh.forward_reactive_energy_sensor != nullptr) {
    jh.forward_reactive_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_RPENERGYA + phase, jh.forward_reactive_energy));
  }
  if (jh.reverse_reactive_energy_sensor != nullptr) {
    jh.reverse_reactive_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_RNENERGYA + phase, jh.reverse_reactive_energy));
  }
  if (jh.apparent_energy_sensor != nullptr) {
    jh.apparent_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_SENERGYA + phase, jh.apparent_energy));
  }
}

}  // namespace esphome::atm90e32
