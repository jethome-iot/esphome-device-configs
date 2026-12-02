// JetHome: what this copy adds to upstream's atm90e32 (#382, #383). Upstream's own code stays in
// atm90e32.cpp; scaling follows the datasheet, Atmel-46003, sections 5.5 and 5.6.

#include "atm90e32.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::atm90e32 {

static const char *const TAG = "atm90e32";

// One count of an energy register is 0.01 CF; at upstream's meter constant of 3200 imp/kWh
// (PLconst 0861C468H) that is 10/3200 Wh, the scale upstream's active energy uses.
static constexpr float ENERGY_WH_PER_COUNT = 10.0f / 3200.0f;
// Mean power registers: 32-bit two's complement, 0.00032 W (var, VA) per count (Table-13, -14).
static constexpr float POWER_PER_COUNT = 0.00032f;

float ATM90E32Component::accumulate_energy_(uint16_t a_register, uint64_t &total) {
  // The register clears when read, so each read is the energy since the last one. 64 bits never
  // wrap: 32 would at 13.4 MWh, eight days at 69 kW, and lose what the sensor had not published.
  total += this->read16_(a_register);
  return static_cast<float>(static_cast<double>(total) * ENERGY_WH_PER_COUNT);
}

// The energy registers are 16-bit and clear on read: 65535 counts hold 204.8 Wh, which a 69 kW
// meter fills in under 11 s. Reading them only at the publish interval (60 s by default) would
// lose energy, so every second a timer drains them into the 64-bit totals the sensors publish.
static constexpr uint32_t ENERGY_DRAIN_MS = 1000;

struct JetHomeEnergy {
  uint16_t a_register;
  uint64_t *total;
  sensor::Sensor *sensor;
};

bool ATM90E32Component::has_jethome_energy_() const {
  for (const auto &jh : this->jh_phase_) {
    for (const auto *s :
         {jh.forward_reactive_energy_sensor, jh.reverse_reactive_energy_sensor, jh.apparent_energy_sensor,
          jh.forward_fundamental_energy_sensor, jh.reverse_fundamental_energy_sensor, jh.forward_harmonic_energy_sensor,
          jh.reverse_harmonic_energy_sensor}) {
      if (s != nullptr)
        return true;
    }
  }
  const auto &c = this->jh_chip_;
  for (const auto *s :
       {c.total_forward_active_energy_sensor, c.total_reverse_active_energy_sensor,
        c.total_forward_reactive_energy_sensor, c.total_reverse_reactive_energy_sensor, c.total_apparent_energy_sensor,
        c.total_forward_fundamental_energy_sensor, c.total_reverse_fundamental_energy_sensor,
        c.total_forward_harmonic_energy_sensor, c.total_reverse_harmonic_energy_sensor}) {
    if (s != nullptr)
      return true;
  }
  return false;
}

void ATM90E32Component::drain_jethome_energy_() {
  // A silent chip reads garbage. The warning status update() leaves can be up to an update
  // interval old, too long for the registers to wait, so each drain asks the chip itself, as
  // update() does: MeterEn reads back 1.
  if (this->read16_(ATM90E32_REGISTER_METEREN) != 1)
    return;
  for (uint8_t phase = 0; phase < 3; phase++) {
    auto &jh = this->jh_phase_[phase];
    const JetHomeEnergy energies[] = {
        {static_cast<uint16_t>(ATM90E32_REGISTER_RPENERGYA + phase), &jh.forward_reactive_energy,
         jh.forward_reactive_energy_sensor},
        {static_cast<uint16_t>(ATM90E32_REGISTER_RNENERGYA + phase), &jh.reverse_reactive_energy,
         jh.reverse_reactive_energy_sensor},
        {static_cast<uint16_t>(ATM90E32_REGISTER_SENERGYA + phase), &jh.apparent_energy, jh.apparent_energy_sensor},
        {static_cast<uint16_t>(ATM90E32_REGISTER_APENERGYAF + phase), &jh.forward_fundamental_energy,
         jh.forward_fundamental_energy_sensor},
        {static_cast<uint16_t>(ATM90E32_REGISTER_ANENERGYAF + phase), &jh.reverse_fundamental_energy,
         jh.reverse_fundamental_energy_sensor},
        {static_cast<uint16_t>(ATM90E32_REGISTER_APENERGYAH + phase), &jh.forward_harmonic_energy,
         jh.forward_harmonic_energy_sensor},
        {static_cast<uint16_t>(ATM90E32_REGISTER_ANENERGYAH + phase), &jh.reverse_harmonic_energy,
         jh.reverse_harmonic_energy_sensor},
    };
    for (const auto &e : energies) {
      if (e.sensor != nullptr)
        this->accumulate_energy_(e.a_register, *e.total);
    }
  }
  auto &c = this->jh_chip_;
  const JetHomeEnergy totals[] = {
      {ATM90E32_REGISTER_APENERGYT, &c.forward_active_energy, c.total_forward_active_energy_sensor},
      {ATM90E32_REGISTER_ANENERGYT, &c.reverse_active_energy, c.total_reverse_active_energy_sensor},
      {ATM90E32_REGISTER_RPENERGYT, &c.forward_reactive_energy, c.total_forward_reactive_energy_sensor},
      {ATM90E32_REGISTER_RNENERGYT, &c.reverse_reactive_energy, c.total_reverse_reactive_energy_sensor},
      {ATM90E32_REGISTER_SAENERGYT, &c.apparent_energy, c.total_apparent_energy_sensor},
      {ATM90E32_REGISTER_APENERGYTF, &c.forward_fundamental_energy, c.total_forward_fundamental_energy_sensor},
      {ATM90E32_REGISTER_ANENERGYTF, &c.reverse_fundamental_energy, c.total_reverse_fundamental_energy_sensor},
      {ATM90E32_REGISTER_APENERGYTH, &c.forward_harmonic_energy, c.total_forward_harmonic_energy_sensor},
      {ATM90E32_REGISTER_ANENERGYTH, &c.reverse_harmonic_energy, c.total_reverse_harmonic_energy_sensor},
  };
  for (const auto &e : totals) {
    if (e.sensor != nullptr)
      this->accumulate_energy_(e.a_register, *e.total);
  }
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

  // Fundamental and harmonic active energies (Table-12): the same 0.01 CF counts.
  if (jh.forward_fundamental_energy_sensor != nullptr) {
    jh.forward_fundamental_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_APENERGYAF + phase, jh.forward_fundamental_energy));
  }
  if (jh.reverse_fundamental_energy_sensor != nullptr) {
    jh.reverse_fundamental_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_ANENERGYAF + phase, jh.reverse_fundamental_energy));
  }
  if (jh.forward_harmonic_energy_sensor != nullptr) {
    jh.forward_harmonic_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_APENERGYAH + phase, jh.forward_harmonic_energy));
  }
  if (jh.reverse_harmonic_energy_sensor != nullptr) {
    jh.reverse_harmonic_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_ANENERGYAH + phase, jh.reverse_harmonic_energy));
  }
}

void ATM90E32Component::update_jethome_chip_() {
  auto &jh = this->jh_chip_;

  // IrmsN (DCH): the neutral current the chip calculates from the three phases, 0.001 A.
  PUBLISH_STATE(jh.neutral_current_sensor, this->read16_(ATM90E32_REGISTER_IRMSN) / 1000.0f);

  // The all-phase sums, at the per-phase scale (Table-13). MMode0 decides which phases count:
  // with current_phases: 2 phase B does not.
  if (jh.total_active_power_sensor != nullptr) {
    const int val = this->read32_(ATM90E32_REGISTER_PMEANT, ATM90E32_REGISTER_PMEANTLSB);
    jh.total_active_power_sensor->publish_state(val * POWER_PER_COUNT);
  }
  if (jh.total_reactive_power_sensor != nullptr) {
    const int val = this->read32_(ATM90E32_REGISTER_QMEANT, ATM90E32_REGISTER_QMEANTLSB);
    jh.total_reactive_power_sensor->publish_state(val * POWER_PER_COUNT);
  }
  if (jh.total_apparent_power_sensor != nullptr) {
    const int val = this->read32_(ATM90E32_REGISTER_SMEANT, ATM90E32_REGISTER_SAMEANTLSB);
    jh.total_apparent_power_sensor->publish_state(val * POWER_PER_COUNT);
  }
  if (jh.total_power_factor_sensor != nullptr) {
    const int16_t pf = static_cast<int16_t>(this->read16_(ATM90E32_REGISTER_PFMEANT));
    jh.total_power_factor_sensor->publish_state(pf / 1000.0f);
  }
  if (jh.total_fundamental_power_sensor != nullptr) {
    const int val = this->read32_(ATM90E32_REGISTER_PMEANTF, ATM90E32_REGISTER_PMEANTFLSB);
    jh.total_fundamental_power_sensor->publish_state(val * POWER_PER_COUNT);
  }
  if (jh.total_harmonic_power_sensor != nullptr) {
    const int val = this->read32_(ATM90E32_REGISTER_PMEANTH, ATM90E32_REGISTER_PMEANTHLSB);
    jh.total_harmonic_power_sensor->publish_state(val * POWER_PER_COUNT);
  }

  if (jh.total_forward_active_energy_sensor != nullptr) {
    jh.total_forward_active_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_APENERGYT, jh.forward_active_energy));
  }
  if (jh.total_reverse_active_energy_sensor != nullptr) {
    jh.total_reverse_active_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_ANENERGYT, jh.reverse_active_energy));
  }
  if (jh.total_forward_reactive_energy_sensor != nullptr) {
    jh.total_forward_reactive_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_RPENERGYT, jh.forward_reactive_energy));
  }
  if (jh.total_reverse_reactive_energy_sensor != nullptr) {
    jh.total_reverse_reactive_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_RNENERGYT, jh.reverse_reactive_energy));
  }
  if (jh.total_apparent_energy_sensor != nullptr) {
    jh.total_apparent_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_SAENERGYT, jh.apparent_energy));
  }
  if (jh.total_forward_fundamental_energy_sensor != nullptr) {
    jh.total_forward_fundamental_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_APENERGYTF, jh.forward_fundamental_energy));
  }
  if (jh.total_reverse_fundamental_energy_sensor != nullptr) {
    jh.total_reverse_fundamental_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_ANENERGYTF, jh.reverse_fundamental_energy));
  }
  if (jh.total_forward_harmonic_energy_sensor != nullptr) {
    jh.total_forward_harmonic_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_APENERGYTH, jh.forward_harmonic_energy));
  }
  if (jh.total_reverse_harmonic_energy_sensor != nullptr) {
    jh.total_reverse_harmonic_energy_sensor->publish_state(
        this->accumulate_energy_(ATM90E32_REGISTER_ANENERGYTH, jh.reverse_harmonic_energy));
  }
}

void ATM90E32Component::dump_jethome_config_() {
  static const char *const PHASES[3] = {"A", "B", "C"};
  for (uint8_t phase = 0; phase < 3; phase++) {
    const auto &jh = this->jh_phase_[phase];
    ESP_LOGCONFIG(TAG, "  Phase %s:", PHASES[phase]);
    LOG_SENSOR("    ", "Voltage Angle", jh.voltage_phase_angle_sensor);
    LOG_SENSOR("    ", "Peak Voltage", jh.peak_voltage_sensor);
    LOG_SENSOR("    ", "Fundamental Power", jh.fundamental_power_sensor);
    LOG_SENSOR("    ", "Forward Reactive Energy", jh.forward_reactive_energy_sensor);
    LOG_SENSOR("    ", "Reverse Reactive Energy", jh.reverse_reactive_energy_sensor);
    LOG_SENSOR("    ", "Apparent Energy", jh.apparent_energy_sensor);
    LOG_SENSOR("    ", "Forward Fundamental Energy", jh.forward_fundamental_energy_sensor);
    LOG_SENSOR("    ", "Reverse Fundamental Energy", jh.reverse_fundamental_energy_sensor);
    LOG_SENSOR("    ", "Forward Harmonic Energy", jh.forward_harmonic_energy_sensor);
    LOG_SENSOR("    ", "Reverse Harmonic Energy", jh.reverse_harmonic_energy_sensor);
    const auto &cal = this->jh_cal_[phase];
    if (cal.pga.has_value())
      ESP_LOGCONFIG(TAG, "    PGA: %ux", 1u << *cal.pga);
    if (cal.phase_degrees.has_value()) {
      ESP_LOGCONFIG(TAG, "    Phase Compensation: %.3f deg (PhiX 0x%04X)", *cal.phase_degrees,
                    phase_compensation_register(*cal.phase_degrees, this->line_freq_));
    }
    if (cal.current_input.has_value())
      ESP_LOGCONFIG(TAG, "    Current Input: code %u", *cal.current_input);
    const auto &ct = this->jh_ct_[phase];
    if (ct.enabled) {
      ESP_LOGCONFIG(TAG,
                    "    Current Transformer: %.1f turns, phase shift %.3f deg, PGA %s\n"
                    "      Reference: gain %u at %.1f turns, %ux; burden %.2f ohm; PGA sized for %.1f A",
                    ct.turns, ct.phase_shift,
                    ct.pga == PGA_AUTO ? "auto"
                                       : (ct.pga == 0   ? "1x"
                                          : ct.pga == 1 ? "2x"
                                                        : "4x"),
                    ct.reference_gain, ct.reference_turns, 1u << ct.reference_pga, ct.burden_ohm,
                    ct.pga_design_current);
    }
    if (cal.voltage_input.has_value())
      ESP_LOGCONFIG(TAG, "    Voltage Input: code %u", *cal.voltage_input);
  }
  const auto &jh = this->jh_chip_;
  LOG_SENSOR("  ", "Neutral Current", jh.neutral_current_sensor);
  LOG_SENSOR("  ", "Total Active Power", jh.total_active_power_sensor);
  LOG_SENSOR("  ", "Total Reactive Power", jh.total_reactive_power_sensor);
  LOG_SENSOR("  ", "Total Apparent Power", jh.total_apparent_power_sensor);
  LOG_SENSOR("  ", "Total Power Factor", jh.total_power_factor_sensor);
  LOG_SENSOR("  ", "Total Fundamental Power", jh.total_fundamental_power_sensor);
  LOG_SENSOR("  ", "Total Harmonic Power", jh.total_harmonic_power_sensor);
  LOG_SENSOR("  ", "Total Forward Active Energy", jh.total_forward_active_energy_sensor);
  LOG_SENSOR("  ", "Total Reverse Active Energy", jh.total_reverse_active_energy_sensor);
  LOG_SENSOR("  ", "Total Forward Reactive Energy", jh.total_forward_reactive_energy_sensor);
  LOG_SENSOR("  ", "Total Reverse Reactive Energy", jh.total_reverse_reactive_energy_sensor);
  LOG_SENSOR("  ", "Total Apparent Energy", jh.total_apparent_energy_sensor);
  LOG_SENSOR("  ", "Total Forward Fundamental Energy", jh.total_forward_fundamental_energy_sensor);
  LOG_SENSOR("  ", "Total Reverse Fundamental Energy", jh.total_reverse_fundamental_energy_sensor);
  LOG_SENSOR("  ", "Total Forward Harmonic Energy", jh.total_forward_harmonic_energy_sensor);
  LOG_SENSOR("  ", "Total Reverse Harmonic Energy", jh.total_reverse_harmonic_energy_sensor);
  LOG_PIN("  IRQ0 Pin: ", this->jh_irq0_pin_);
  LOG_PIN("  WarnOut Pin: ", this->jh_warnout_pin_);
  if (!std::isnan(this->jh_threshold_phase_loss_v_))
    ESP_LOGCONFIG(TAG, "  Phase Loss Threshold: %.1f V", this->jh_threshold_phase_loss_v_);
  if (!std::isnan(this->jh_threshold_neutral_current_a_))
    ESP_LOGCONFIG(TAG, "  Neutral Current Warning: %.3f A", this->jh_threshold_neutral_current_a_);
#ifdef USE_BINARY_SENSOR
  ESP_LOGCONFIG(TAG, "  Status Flags: %u", this->jh_flag_count_);
#endif
}

// Upstream's write_thresholds_() calls this with the configuration unlocked, whenever it writes the
// gains: at setup and after every calibration, so PhaseLossTh follows the gain as SagTh does.
void ATM90E32Component::write_jethome_thresholds_(uint16_t min_voltage_gain) {
  if (!std::isnan(this->jh_threshold_phase_loss_v_)) {
    // PhaseLossTh is scaled as SagTh is (both map 0xFFFF to the ADC's full-scale peak), at the
    // lowest voltage gain of the configured phases, so no phase reports a loss above the level.
    const uint16_t th = calculate_voltage_threshold_from_volts(this->jh_threshold_phase_loss_v_, min_voltage_gain);
    ESP_LOGD(TAG, "PhaseLossTh=0x%04X", th);
    this->write16_(ATM90E32_REGISTER_PHASELOSSTH, th);
  }
  if (!std::isnan(this->jh_threshold_neutral_current_a_)) {
    // InWarnTh: the calculated neutral current in mA (p. 46).
    const float ma = std::round(this->jh_threshold_neutral_current_a_ * 1000.0f);
    this->write16_(ATM90E32_REGISTER_INWARNTH, static_cast<uint16_t>(std::clamp(ma, 0.0f, 65535.0f)));
  }
}

uint16_t ATM90E32Component::phase_compensation_register(float degrees, int line_freq) {
  // One 2.048 MHz cycle is 360 * f / 2.048e6 degrees: 0.0088 at 50 Hz. The field holds 255 of them.
  if (std::isnan(degrees))
    return 0;
  const float cycles = std::round(std::fabs(degrees) * 2.048e6f / (360.0f * line_freq));
  const uint16_t field = static_cast<uint16_t>(std::min(cycles, 255.0f));
  return degrees < 0 ? static_cast<uint16_t>(0x8000 | field) : field;
}

// What the configured calibration and input registers hold, as address and value pairs.
uint8_t ATM90E32Component::collect_jethome_calibration_(JetHomeRegister (&out)[JH_MAX_CALIBRATION]) const {
  uint8_t n = 0;
  auto add = [&](uint16_t address, uint16_t value) {
    if (n < JH_MAX_CALIBRATION)
      out[n++] = {address, value};
  };

  static const uint16_t PHI[3] = {ATM90E32_REGISTER_PHIA, ATM90E32_REGISTER_PHIB, ATM90E32_REGISTER_PHIC};
  static const uint16_t PQGAIN[3] = {ATM90E32_REGISTER_PQGAINA, ATM90E32_REGISTER_PQGAINB, ATM90E32_REGISTER_PQGAINC};
  static const uint16_t PHI_IRMS01[3] = {ATM90E32_REGISTER_PHIAIRMS01, ATM90E32_REGISTER_PHIBIRMS01,
                                         ATM90E32_REGISTER_PHICIRMS01};
  static const uint16_t PHI_IRMS2[3] = {ATM90E32_REGISTER_PHIAIRMS2, ATM90E32_REGISTER_PHIBIRMS2,
                                        ATM90E32_REGISTER_PHICIRMS2};
  static const uint16_t GAIN_IRMS01[3] = {ATM90E32_REGISTER_GAINAIRMS01, ATM90E32_REGISTER_GAINBIRMS01,
                                          ATM90E32_REGISTER_GAINCIRMS01};
  static const uint16_t GAIN_IRMS2[3] = {ATM90E32_REGISTER_GAINAIRMS2, ATM90E32_REGISTER_GAINBIRMS2,
                                         ATM90E32_REGISTER_GAINCIRMS2};

  // ChannelMapI/U (pp. 42-43): 3 bits a phase at bits 2:0, 6:4, 10:8. Power-on: I0/I1/I2 and U0/U1/U2.
  bool map_current = false, map_voltage = false;
  uint16_t channel_map_i = 0x0210, channel_map_u = 0x0654;
  uint8_t current_input[3] = {0, 1, 2};
  for (uint8_t phase = 0; phase < 3; phase++) {
    const auto &cal = this->jh_cal_[phase];
    if (cal.current_input.has_value()) {
      map_current = true;
      current_input[phase] = *cal.current_input;
      channel_map_i = (channel_map_i & ~(0x7 << (4 * phase))) | (*cal.current_input << (4 * phase));
    }
    if (cal.voltage_input.has_value()) {
      map_voltage = true;
      channel_map_u = (channel_map_u & ~(0x7 << (4 * phase))) | (*cal.voltage_input << (4 * phase));
    }
  }
  if (map_current)
    add(ATM90E32_REGISTER_CHANNELMAPI, channel_map_i);
  if (map_voltage)
    add(ATM90E32_REGISTER_CHANNELMAPU, channel_map_u);

  // MMode1 (p. 57): 2 bits of PGA for each current ADC input, I1 (bits 1:0) to I3 (bits 5:4), which
  // ChannelMapI calls I0-I2. A phase's own gain_pga goes to the input it reads; the rest keep upstream's.
  uint16_t mmode1 = this->pga_gain_;
  bool own_pga = false;
  for (uint8_t phase = 0; phase < 3; phase++) {
    const auto &cal = this->jh_cal_[phase];
    if (!cal.pga.has_value() || current_input[phase] > 2)
      continue;
    own_pga = true;
    const uint8_t shift = 2 * current_input[phase];
    mmode1 = (mmode1 & ~(0x3 << shift)) | ((*cal.pga & 0x3) << shift);
  }
  if (own_pga)
    add(ATM90E32_REGISTER_MMODE1, mmode1);

  for (uint8_t phase = 0; phase < 3; phase++) {
    const auto &cal = this->jh_cal_[phase];
    if (cal.phase_degrees.has_value())
      add(PHI[phase], phase_compensation_register(*cal.phase_degrees, this->line_freq_));
    if (cal.energy_gain.has_value())
      add(PQGAIN[phase], static_cast<uint16_t>(*cal.energy_gain));
    if (cal.fundamental_power_offset.has_value())
      add(ATM90E32_REGISTER_POFFSETAF + phase, static_cast<uint16_t>(*cal.fundamental_power_offset));
    if (cal.fundamental_power_gain.has_value())
      add(ATM90E32_REGISTER_PGAINAF + phase, static_cast<uint16_t>(*cal.fundamental_power_gain));
    if (cal.segment.has_value()) {
      const auto &seg = *cal.segment;
      add(PHI_IRMS01[phase], static_cast<uint16_t>(seg.phi[1] << 8 | seg.phi[0]));
      add(PHI_IRMS2[phase], seg.phi[2]);
      add(GAIN_IRMS01[phase], static_cast<uint16_t>(seg.gain[1] << 8 | seg.gain[0]));
      add(GAIN_IRMS2[phase], seg.gain[2]);
    }
  }

  // UGainTAB holds A in bits 7:0 and B in 15:8; UGainTC holds C (p. 51). A phase left out keeps 0.
  if (this->jh_cal_[0].voltage_temperature.has_value() || this->jh_cal_[1].voltage_temperature.has_value()) {
    add(ATM90E32_REGISTER_UGAINTAB, static_cast<uint16_t>(this->jh_cal_[1].voltage_temperature.value_or(0) << 8 |
                                                          this->jh_cal_[0].voltage_temperature.value_or(0)));
  }
  if (this->jh_cal_[2].voltage_temperature.has_value())
    add(ATM90E32_REGISTER_UGAINTC, *this->jh_cal_[2].voltage_temperature);

  if (this->jh_compensation_reference_.has_value()) {
    const auto &ref = *this->jh_compensation_reference_;
    add(ATM90E32_REGISTER_F0, ref.f0);
    add(ATM90E32_REGISTER_T0, static_cast<uint8_t>(ref.t0));
    add(ATM90E32_REGISTER_LOGIRMS0, ref.log_irms0);
    add(ATM90E32_REGISTER_LOGIRMS1, ref.log_irms1);
    add(ATM90E32_REGISTER_PHIFREQCOMP, ref.phi_freq);
  }
  return n;
}

// The calibration and input registers, all in 00H-6FH, so written with the configuration unlocked.
void ATM90E32Component::write_jethome_calibration_() {
  JetHomeRegister regs[JH_MAX_CALIBRATION];
  const uint8_t n = this->collect_jethome_calibration_(regs);
  for (uint8_t i = 0; i < n; i++)
    this->write16_(regs[i].address, regs[i].value);
}

bool ATM90E32Component::verify_jethome_calibration_() {
  JetHomeRegister regs[JH_MAX_CALIBRATION];
  const uint8_t n = this->collect_jethome_calibration_(regs);
  bool ok = true;
  for (uint8_t i = 0; i < n; i++) {
    const uint16_t read = this->read16_(regs[i].address);
    if (read != regs[i].value) {
      ESP_LOGW(TAG, "Register 0x%02X reads 0x%04X after writing 0x%04X", regs[i].address, read, regs[i].value);
      ok = false;
    }
  }
  return ok;
}

// The thresholds the gains scale hold what upstream's write_thresholds_() computes from the gain
// registers: SagTh and PhaseLossTh at the lowest voltage gain of the configured phases, OVTh at
// the highest, OITh at the highest current gain (C000H when no current peak is set), InWarnTh as
// set. This repeats its arithmetic to check the chip took them.
bool ATM90E32Component::verify_jethome_thresholds_() {
  uint16_t v_min = UINT16_MAX, v_max = 0, i_max = 0;
  for (uint8_t p = 0; p < 3; p++) {
    if (this->has_config_voltage_gain_[p]) {
      const uint16_t g = this->read16_(this->voltage_gain_registers[p]);
      v_min = std::min(v_min, g);
      v_max = std::max(v_max, g);
    }
    if (this->has_config_current_gain_[p])
      i_max = std::max(i_max, this->read16_(this->current_gain_registers[p]));
  }
  if (v_max == 0)
    v_min = 0;
  JetHomeRegister expected[5];
  uint8_t n = 0;
  expected[n++] = {ATM90E32_REGISTER_SAGTH,
                   calculate_voltage_threshold_from_volts(this->threshold_voltage_sag_v_, v_min)};
  expected[n++] = {ATM90E32_REGISTER_OVTH,
                   calculate_voltage_threshold_from_volts(this->threshold_voltage_peak_v_, v_max)};
  expected[n++] = {ATM90E32_REGISTER_OITH,
                   std::isnan(this->threshold_current_peak_a_)
                       ? static_cast<uint16_t>(0xC000)
                       : calculate_current_threshold_from_amps(this->threshold_current_peak_a_, i_max)};
  if (!std::isnan(this->jh_threshold_phase_loss_v_)) {
    expected[n++] = {ATM90E32_REGISTER_PHASELOSSTH,
                     calculate_voltage_threshold_from_volts(this->jh_threshold_phase_loss_v_, v_min)};
  }
  if (!std::isnan(this->jh_threshold_neutral_current_a_)) {
    const float ma = std::round(this->jh_threshold_neutral_current_a_ * 1000.0f);
    expected[n++] = {ATM90E32_REGISTER_INWARNTH, static_cast<uint16_t>(std::clamp(ma, 0.0f, 65535.0f))};
  }
  bool ok = true;
  for (uint8_t i = 0; i < n; i++) {
    const uint16_t read = this->read16_(expected[i].address);
    if (read != expected[i].value) {
      ESP_LOGW(TAG, "Threshold 0x%02X reads 0x%04X, expected 0x%04X", expected[i].address, read, expected[i].value);
      ok = false;
    }
  }
  return ok;
}

// The ADC takes 720 mV rms at its input (application note 46103, 4.2.4: PGA x R x I / N).
static constexpr double ADC_INPUT_MAX_VRMS = 0.72;

bool ATM90E32Component::current_transformer_gain(uint16_t reference_gain, float reference_turns, uint8_t reference_pga,
                                                 float burden_ohm, float pga_design_current, float turns, uint8_t pga,
                                                 uint16_t &gain_out, uint8_t &pga_out) {
  if (!(turns > 0) || !std::isfinite(turns) || !(reference_turns > 0) || reference_gain == 0 || reference_pga > 2)
    return false;
  // Igain is proportional to the turns over the PGA: the secondary current falls with the turns,
  // and a higher PGA does part of the gain in the ADC.
  // In double, as the build's check does, so both land on the same count.
  auto gain_at = [&](uint8_t code) {
    return std::round(double(reference_gain) * (double(turns) / double(reference_turns)) * double(1u << reference_pga) /
                      double(1u << code));
  };
  auto fits = [](double gain) { return gain >= 1.0 && gain <= 65535.0; };
  if (pga != PGA_AUTO) {
    if (pga > 2 || !fits(gain_at(pga)))
      return false;
    gain_out = static_cast<uint16_t>(gain_at(pga));
    pga_out = pga;
    return true;
  }
  if (!(burden_ohm > 0) || !(pga_design_current > 0))
    return false;
  // The highest PGA that keeps the design current within the ADC's range and the gain within 16 bits.
  for (int code = 2; code >= 0; code--) {
    const double input_vrms = double(1u << code) * double(burden_ohm) * double(pga_design_current) / double(turns);
    if (input_vrms >= ADC_INPUT_MAX_VRMS || !fits(gain_at(code)))
      continue;
    gain_out = static_cast<uint16_t>(gain_at(code));
    pga_out = static_cast<uint8_t>(code);
    return true;
  }
  return false;
}

// Before upstream's setup writes the gains: each phase with a transformer gets the gain and PGA its
// turns call for, and its phase shift on top of the phase's own calibration.
void ATM90E32Component::prepare_jethome_ct_() {
  for (uint8_t phase = 0; phase < 3; phase++) {
    auto &ct = this->jh_ct_[phase];
    if (!ct.enabled)
      continue;
    auto &cal = this->jh_cal_[phase];
    ct.board_phase = cal.phase_degrees.value_or(0.0f);
    // gain_ct is the reference; the gain the chip runs is derived from it, now and at run time.
    ct.reference_gain = this->phase_[phase].ct_gain_;
    uint16_t gain;
    uint8_t pga;
    if (!current_transformer_gain(ct.reference_gain, ct.reference_turns, ct.reference_pga, ct.burden_ohm,
                                  ct.pga_design_current, ct.turns, ct.pga, gain, pga)) {
      ESP_LOGE(TAG, "Phase %c: no PGA gives a current gain for %.1f turns; gain_ct kept", "ABC"[phase], ct.turns);
      continue;
    }
    this->phase_[phase].ct_gain_ = gain;
    cal.pga = pga;
    cal.phase_degrees = ct.board_phase + ct.phase_shift;
  }
}

bool ATM90E32Component::current_transformer_update_(uint8_t phase, float turns, float phase_shift, uint8_t pga,
                                                    JetHomeCalibrationUpdate &update) const {
  if (phase > 2 || !this->jh_ct_[phase].enabled) {
    ESP_LOGW(TAG, "Current transformer for phase %u not written: the phase has no current_transformer", phase);
    return false;
  }
  const auto &ct = this->jh_ct_[phase];
  uint16_t gain;
  uint8_t code;
  if (!current_transformer_gain(ct.reference_gain, ct.reference_turns, ct.reference_pga, ct.burden_ohm,
                                ct.pga_design_current, turns, pga, gain, code)) {
    ESP_LOGW(TAG, "Phase %c: no PGA gives a current gain for %.1f turns; nothing written", "ABC"[phase], turns);
    return false;
  }
  if (!std::isnan(this->threshold_current_peak_a_)) {
    // OITh is written at the highest current gain of the configured phases: a gain that leaves no
    // room for current_peak would have the register clamp it, and the over-current alarm move.
    uint16_t highest = gain;
    for (uint8_t p = 0; p < 3; p++) {
      if (p != phase && this->has_config_current_gain_[p])
        highest = std::max(highest, this->gain_phase_[p].current_gain);
    }
    const float limit = 65535.0f * highest / (1000.0f * std::sqrt(2.0f) * 16384.0f);
    if (this->threshold_current_peak_a_ > limit) {
      ESP_LOGW(TAG, "Phase %c: at gain %u current_peak %.1f A cannot fit OITh (at most %.1f A); nothing written",
               "ABC"[phase], gain, this->threshold_current_peak_a_, limit);
      return false;
    }
  }
  update = JetHomeCalibrationUpdate{};
  update.current_gain = gain;
  update.pga = code;
  update.phase_degrees = ct.board_phase + phase_shift;
  return this->check_phase_calibration_(phase, update);
}

bool ATM90E32Component::can_apply_current_transformer(uint8_t phase, float turns, float phase_shift,
                                                      uint8_t pga) const {
  JetHomeCalibrationUpdate update;
  return this->current_transformer_update_(phase, turns, phase_shift, pga, update);
}

bool ATM90E32Component::apply_current_transformer(uint8_t phase, float turns, float phase_shift, uint8_t pga) {
  JetHomeCalibrationUpdate update;
  if (!this->current_transformer_update_(phase, turns, phase_shift, pga, update))
    return false;
  auto &ct = this->jh_ct_[phase];
  bool written = false;
  const bool ok = this->apply_phase_calibration_(phase, update, &written);
  // Once anything went to the chip, it holds this setting (or part of it, which the caller learns
  // from false): the next change derives from it, not from the one before.
  if (written) {
    ct.turns = turns;
    ct.phase_shift = phase_shift;
    ct.pga = pga;
  }
  return ok;
}

bool ATM90E32Component::apply_phase_calibration(uint8_t phase, const JetHomeCalibrationUpdate &update, bool *written) {
  if (written != nullptr)
    *written = false;
  if (phase > 2 || !this->jh_ct_[phase].enabled)
    return this->apply_phase_calibration_(phase, update, written);
  // A phase with a transformer: its model owns the current gain and the PGA, and the phase given
  // here is the board's, which the transformer's shift adds to.
  auto &ct = this->jh_ct_[phase];
  if (update.current_gain.has_value() || update.pga.has_value()) {
    ESP_LOGW(TAG, "Phase %c calibration not written: its current_transformer sets the current gain and PGA",
             "ABC"[phase]);
    return false;
  }
  JetHomeCalibrationUpdate total = update;
  if (update.phase_degrees.has_value())
    total.phase_degrees = *update.phase_degrees + ct.phase_shift;
  bool any = false;
  const bool ok = this->apply_phase_calibration_(phase, total, &any);
  if (any && update.phase_degrees.has_value())
    ct.board_phase = *update.phase_degrees;
  if (written != nullptr)
    *written = any;
  return ok;
}

bool ATM90E32Component::check_phase_calibration_(uint8_t phase, const JetHomeCalibrationUpdate &update) const {
  if (phase > 2) {
    ESP_LOGW(TAG, "Calibration for phase %u not written: there are phases 0-2", phase);
    return false;
  }
  const char name = "ABC"[phase];
  if (this->is_failed()) {
    ESP_LOGW(TAG, "Phase %c calibration not written: the chip failed setup", name);
    return false;
  }
  if (update.pga.has_value()) {
    if (*update.pga > 2) {
      ESP_LOGW(TAG, "Phase %c calibration not written: PGA code %u is not 1X, 2X or 4X", name, *update.pga);
      return false;
    }
    if (this->jh_cal_[phase].current_input.value_or(phase) > 2) {
      ESP_LOGW(TAG, "Phase %c calibration not written: its current input has no PGA", name);
      return false;
    }
  }
  if (update.phase_degrees.has_value()) {
    const float limit = 255.0f * 360.0f * this->line_freq_ / 2.048e6f;
    if (std::isnan(*update.phase_degrees) || std::fabs(*update.phase_degrees) > limit) {
      ESP_LOGW(TAG, "Phase %c calibration not written: phase compensation %.3f is past %.3f degrees", name,
               *update.phase_degrees, limit);
      return false;
    }
  }
  if ((update.voltage_gain.has_value() || update.current_gain.has_value()) && this->enable_gain_calibration_) {
    // Upstream's gain calibration stores every phase's gain from the same cache; a gain written
    // here would be saved by its next run. One owner for the gains.
    ESP_LOGW(TAG, "Phase %c calibration not written: gains belong to enable_gain_calibration", name);
    return false;
  }
  return true;
}

bool ATM90E32Component::apply_phase_calibration_(uint8_t phase, const JetHomeCalibrationUpdate &update, bool *written) {
  if (written != nullptr)
    *written = false;
  // Everything is checked before the first write, so a refused update writes nothing.
  if (!this->check_phase_calibration_(phase, update))
    return false;
  const char name = "ABC"[phase];
  // The gains go through upstream's path, which rewrites the thresholds they scale (SagTh, OVTh,
  // OITh, and PhaseLossTh here) under one unlock, and can verify them.
  const bool gains = update.voltage_gain.has_value() || update.current_gain.has_value();
  if (update.voltage_gain.has_value())
    this->gain_phase_[phase].voltage_gain = *update.voltage_gain;
  if (update.current_gain.has_value())
    this->gain_phase_[phase].current_gain = *update.current_gain;
  auto &cal = this->jh_cal_[phase];
  if (update.pga.has_value()) {
    // The PGA belongs to the ADC input: every phase reading this one's input takes the new value,
    // or the other phase's would be written over it.
    auto input_of = [this](uint8_t p) { return this->jh_cal_[p].current_input.value_or(p); };
    for (uint8_t other = 0; other < 3; other++) {
      if (other == phase || input_of(other) == input_of(phase))
        this->jh_cal_[other].pga = *update.pga;
    }
  }
  if (update.phase_degrees.has_value())
    cal.phase_degrees = *update.phase_degrees;
  if (update.energy_gain.has_value())
    cal.energy_gain = *update.energy_gain;
  if (update.fundamental_power_offset.has_value())
    cal.fundamental_power_offset = *update.fundamental_power_offset;
  if (update.fundamental_power_gain.has_value())
    cal.fundamental_power_gain = *update.fundamental_power_gain;

  if (written != nullptr)
    *written = true;
  if (gains)
    this->write_gains_to_registers_();
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x55AA);
  this->write_jethome_calibration_();
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x0000);  // relatches the configuration CRC (p. 39)

  bool gains_ok = true;
  if (gains && !this->verify_gain_writes_()) {
    // The peak current and the thresholds scale by the gain the chip runs, so a write that did
    // not take must not stay in the cache.
    // Upstream writes all three phases' gains, so any of them may have failed.
    gains_ok = false;
    for (uint8_t p = 0; p < 3; p++) {
      this->gain_phase_[p].voltage_gain = this->read16_(this->voltage_gain_registers[p]);
      this->gain_phase_[p].current_gain = this->read16_(this->current_gain_registers[p]);
    }
  }
  const bool thresholds_ok = !gains || this->verify_jethome_thresholds_();
  const bool ok = gains_ok && thresholds_ok && this->verify_jethome_calibration_();
  ESP_LOGI(TAG, "Phase %c calibration written%s", name, ok ? "" : ", but it does not read back");
  return ok;
}

bool ATM90E32Component::apply_board_calibration(const BoardCalibration &calibration, bool *written) {
  if (written != nullptr)
    *written = false;
  if (this->is_failed()) {
    ESP_LOGW(TAG, "Board calibration not written: the chip failed setup");
    return false;
  }
  bool gains = false, offsets = false;
  for (const auto &b : calibration.phase) {
    gains |= b.voltage_gain.has_value() || b.current_gain.has_value();
    offsets |= b.voltage_offset.has_value() || b.current_offset.has_value() || b.active_power_offset.has_value() ||
               b.reactive_power_offset.has_value();
  }
  // One owner for what upstream's calibration stores and restores at each boot.
  if (gains && this->enable_gain_calibration_) {
    ESP_LOGW(TAG, "Board calibration not written: gains belong to enable_gain_calibration");
    return false;
  }
  if (offsets && this->enable_offset_calibration_) {
    ESP_LOGW(TAG, "Board calibration not written: offsets belong to enable_offset_calibration");
    return false;
  }
  if (!(calibration.current_scale > 0) || !std::isfinite(calibration.current_scale)) {
    ESP_LOGW(TAG, "Board calibration not written: current scale %f is not a number of turns",
             calibration.current_scale);
    return false;
  }

  // Everything is checked before the first write, so a refusal leaves the chip as it was.
  struct Plan {
    optional<uint16_t> current_gain;
    uint8_t pga{0};
    float board_phase{0};
  } plan[3];
  const float limit = 255.0f * 360.0f * this->line_freq_ / 2.048e6f;
  for (uint8_t p = 0; p < 3; p++) {
    const auto &b = calibration.phase[p];
    const auto &ct = this->jh_ct_[p];
    const auto &cal = this->jh_cal_[p];
    const char name = "ABC"[p];
    // ChannelMapI/U codes: I0-I2 are 0-2, U0-U2 are 4-6.
    if (cal.current_input.value_or(p) != p || cal.voltage_input.value_or(p + 4) != p + 4) {
      ESP_LOGW(TAG, "Board calibration not written: phase %c reads another input than the station calibrated", name);
      return false;
    }
    if (b.current_gain.has_value()) {
      if (b.pga > 2) {
        ESP_LOGW(TAG, "Board calibration not written: phase %c PGA code %u is not 1X, 2X or 4X", name, b.pga);
        return false;
      }
      if (ct.enabled) {
        uint16_t gain;
        if (!current_transformer_gain(*b.current_gain, calibration.current_scale, b.pga, ct.burden_ohm,
                                      ct.pga_design_current, ct.turns, ct.pga, gain, plan[p].pga)) {
          ESP_LOGW(TAG, "Board calibration not written: no PGA gives phase %c a current gain for %.1f turns", name,
                   ct.turns);
          return false;
        }
        plan[p].current_gain = gain;
      } else {
        plan[p].current_gain = *b.current_gain;
        plan[p].pga = b.pga;
      }
    }
    // A delay in cycles is a time, so it holds at any line frequency; in degrees it is at this one.
    plan[p].board_phase = b.phase_cycles.has_value() ? *b.phase_cycles * 360.0f * this->line_freq_ / 2.048e6f
                          : ct.enabled               ? ct.board_phase
                                                     : cal.phase_degrees.value_or(0.0f);
    const float total = plan[p].board_phase + (ct.enabled ? ct.phase_shift : 0.0f);
    if (std::fabs(total) > limit) {
      ESP_LOGW(TAG, "Board calibration not written: phase %c compensation %.3f is past %.3f degrees", name, total,
               limit);
      return false;
    }
  }
  if (!std::isnan(this->threshold_current_peak_a_)) {
    // OITh is written at the highest current gain of the configured phases (see
    // current_transformer_update_()).
    uint16_t highest = 0;
    for (uint8_t p = 0; p < 3; p++) {
      if (this->has_config_current_gain_[p])
        highest = std::max(highest, plan[p].current_gain.value_or(this->gain_phase_[p].current_gain));
    }
    const float room = 65535.0f * highest / (1000.0f * std::sqrt(2.0f) * 16384.0f);
    if (this->threshold_current_peak_a_ > room) {
      ESP_LOGW(TAG, "Board calibration not written: at gain %u current_peak %.1f A cannot fit OITh (at most %.1f A)",
               highest, this->threshold_current_peak_a_, room);
      return false;
    }
  }
  {
    // The voltage thresholds are written at the voltage gains too (write_thresholds_()): SagTh and
    // PhaseLossTh at the lowest of the configured phases, OVTh at the highest. A gain that leaves one
    // no room would have its register clamp it, and the alarm move.
    uint16_t lowest = UINT16_MAX, highest = 0;
    for (uint8_t p = 0; p < 3; p++) {
      if (!this->has_config_voltage_gain_[p])
        continue;
      const uint16_t g = calibration.phase[p].voltage_gain.value_or(this->gain_phase_[p].voltage_gain);
      lowest = std::min(lowest, g);
      highest = std::max(highest, g);
    }
    auto room = [](uint16_t gain) { return 65535.0f * gain / (100.0f * std::sqrt(2.0f) * 16384.0f); };
    const struct {
      const char *name;
      float volts;
      uint16_t gain;
    } thresholds[] = {
        {"voltage_sag", this->threshold_voltage_sag_v_, lowest},
        {"voltage_phase_loss_v", this->jh_threshold_phase_loss_v_, lowest},
        {"voltage_peak", this->threshold_voltage_peak_v_, highest},
    };
    for (const auto &t : thresholds) {
      if (highest == 0 || std::isnan(t.volts) || t.volts <= room(t.gain))
        continue;
      ESP_LOGW(TAG,
               "Board calibration not written: at voltage gain %u %s %.1f V cannot fit its register (at most "
               "%.1f V)",
               t.gain, t.name, t.volts, room(t.gain));
      return false;
    }
  }

  for (uint8_t p = 0; p < 3; p++) {
    const auto &b = calibration.phase[p];
    auto &ct = this->jh_ct_[p];
    auto &cal = this->jh_cal_[p];
    if (b.voltage_gain.has_value())
      this->gain_phase_[p].voltage_gain = *b.voltage_gain;
    if (plan[p].current_gain.has_value()) {
      this->gain_phase_[p].current_gain = *plan[p].current_gain;
      cal.pga = plan[p].pga;
      if (ct.enabled) {
        // The transformer's gain derives from the board's now, at boot and at every later change.
        ct.reference_gain = *b.current_gain;
        ct.reference_turns = calibration.current_scale;
        ct.reference_pga = b.pga;
      }
    }
    if (ct.enabled) {
      ct.board_phase = plan[p].board_phase;
      cal.phase_degrees = ct.board_phase + ct.phase_shift;
    } else if (b.phase_cycles.has_value()) {
      cal.phase_degrees = plan[p].board_phase;
    }
    if (b.energy_gain.has_value())
      cal.energy_gain = *b.energy_gain;
  }

  if (written != nullptr)
    *written = true;
  if (gains)
    this->write_gains_to_registers_();
  for (uint8_t p = 0; p < 3; p++) {
    const auto &b = calibration.phase[p];
    if (b.voltage_offset.has_value() || b.current_offset.has_value()) {
      this->write_offsets_to_registers_(p, b.voltage_offset.value_or(this->offset_phase_[p].first_offset),
                                        b.current_offset.value_or(this->offset_phase_[p].second_offset),
                                        OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_VOLTAGE_CURRENT);
    }
    if (b.active_power_offset.has_value() || b.reactive_power_offset.has_value()) {
      this->write_offsets_to_registers_(p, b.active_power_offset.value_or(this->power_offset_phase_[p].first_offset),
                                        b.reactive_power_offset.value_or(this->power_offset_phase_[p].second_offset),
                                        OffsetCalibrationType::OFFSET_CALIBRATION_TYPE_POWER);
    }
  }
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x55AA);
  this->write_jethome_calibration_();
  this->write16_(ATM90E32_REGISTER_CFGREGACCEN, 0x0000);  // relatches the configuration CRC (p. 39)

  bool ok = true;
  if (gains && !this->verify_gain_writes_()) {
    // As in apply_phase_calibration_(): the cache follows what the chip runs.
    ok = false;
    for (uint8_t p = 0; p < 3; p++) {
      this->gain_phase_[p].voltage_gain = this->read16_(this->voltage_gain_registers[p]);
      this->gain_phase_[p].current_gain = this->read16_(this->current_gain_registers[p]);
    }
  }
  if (gains && !this->verify_jethome_thresholds_())
    ok = false;
  if (!this->verify_jethome_calibration_())
    ok = false;
  for (uint8_t p = 0; p < 3; p++) {
    const JetHomeRegister written[] = {
        {this->voltage_offset_registers[p], static_cast<uint16_t>(this->offset_phase_[p].first_offset)},
        {this->current_offset_registers[p], static_cast<uint16_t>(this->offset_phase_[p].second_offset)},
        {this->power_offset_registers[p], static_cast<uint16_t>(this->power_offset_phase_[p].first_offset)},
        {this->reactive_power_offset_registers[p], static_cast<uint16_t>(this->power_offset_phase_[p].second_offset)},
    };
    for (const auto &reg : written) {
      const uint16_t read = this->read16_(reg.address);
      if (read != reg.value) {
        ESP_LOGW(TAG, "Register 0x%02X reads 0x%04X after writing 0x%04X", reg.address, read, reg.value);
        ok = false;
      }
    }
  }
  ESP_LOGI(TAG, "Board calibration written%s", ok ? "" : ", but it does not read back");
  return ok;
}

// Written with the configuration unlocked, at the end of upstream's setup.
void ATM90E32Component::configure_jethome_() {
  this->write_jethome_calibration_();
  if (this->has_jethome_energy_())
    this->set_interval("jethome_energy", ENERGY_DRAIN_MS, [this]() { this->drain_jethome_energy_(); });
  if (this->jh_irq0_pin_ != nullptr)
    this->jh_irq0_pin_->setup();
  if (this->jh_warnout_pin_ != nullptr)
    this->jh_warnout_pin_->setup();

#ifdef USE_BINARY_SENSOR
  if (this->jh_irq0_pin_ != nullptr) {
    // IRQ0 follows EMMIntState0, and IRQ1 (EMMIntState1) is merged into it (IRQ0MergeCfg, p. 47):
    // on the meter's boards IRQ1 does not reach the CPU. WarnOut is not merged: it is a level, so a
    // lasting CRC error would hold IRQ0 and keep the loop reading. It has its own pin, or the CRC
    // bits read at each update.
    uint16_t enable[2]{0, 0};
    for (uint8_t i = 0; i < this->jh_flag_count_; i++) {
      if (this->jh_flags_[i].reg < 2)
        enable[this->jh_flags_[i].reg] |= this->jh_flags_[i].mask;
    }
    this->write16_(ATM90E32_REGISTER_EMMINTEN0, enable[0]);
    this->write16_(ATM90E32_REGISTER_EMMINTEN1, enable[1]);
    this->write16_(ATM90E32_REGISTER_IRQ0MERGECFG, 0x0001);
    this->write16_(ATM90E32_REGISTER_EMMINTSTATE0, 0xFFFF);
    this->write16_(ATM90E32_REGISTER_EMMINTSTATE1, 0xFFFF);
  }
#endif
}

void ATM90E32Component::loop_jethome_() {
#ifdef USE_BINARY_SENSOR
  // WarnOut is a level: the flags are read when it changes. IRQ0 latches: it stays asserted until
  // the events are cleared.
  const bool warn = this->jh_warnout_pin_ != nullptr && this->jh_warnout_pin_->digital_read();
  const bool warn_changed = this->jh_warnout_pin_ != nullptr && warn != this->jh_last_warn_;
  const bool irq = this->jh_irq0_pin_ != nullptr && this->jh_irq0_pin_->digital_read();
  if (!warn_changed && !irq)
    return;
  // A flag that keeps changing would hold IRQ0, and a silent chip keeps a change pending: the pins
  // are served at most every 100 ms.
  const uint32_t now = millis();
  if (now - this->jh_last_irq_ms_ < 100)
    return;
  this->jh_last_irq_ms_ = now;
  // Flags read from a dead bus mean nothing. The warning status update() leaves can be an update
  // interval old, so the chip is asked itself, as update() does: MeterEn reads back 1.
  if (this->read16_(ATM90E32_REGISTER_METEREN) != 1)
    return;
  this->jh_last_warn_ = warn;
  if (irq) {
    // The interrupt status bits latch a change; clearing them (write 1 to clear) releases IRQ0.
    const uint16_t int0 = this->read16_(ATM90E32_REGISTER_EMMINTSTATE0);
    const uint16_t int1 = this->read16_(ATM90E32_REGISTER_EMMINTSTATE1);
    if (int0 != 0)
      this->write16_(ATM90E32_REGISTER_EMMINTSTATE0, int0);
    if (int1 != 0)
      this->write16_(ATM90E32_REGISTER_EMMINTSTATE1, int1);
  }
  this->poll_jethome_status_();
#endif
}

#ifdef USE_BINARY_SENSOR
void ATM90E32Component::add_status_flag(binary_sensor::BinarySensor *sensor, uint8_t reg, uint16_t mask) {
  // Codegen refuses more flags than the table holds; this only guards a hand-written call.
  if (this->jh_flag_count_ >= JH_MAX_FLAGS || reg > 3) {
    ESP_LOGE(TAG, "Status flag dropped: reg %u, mask 0x%04X (table of %u full or reg unknown)", reg, mask,
             JH_MAX_FLAGS);
    return;
  }
  this->jh_flags_[this->jh_flag_count_++] = {sensor, reg, mask};
  if (reg < 3)
    this->jh_reads_reg_[reg] = true;
}

void ATM90E32Component::poll_jethome_status_() {
  if (this->jh_flag_count_ == 0)
    return;
  bool warn_from_pin = this->jh_warnout_pin_ != nullptr;
  bool read_crc = this->jh_reads_reg_[2];
  for (uint8_t i = 0; i < this->jh_flag_count_; i++)
    read_crc |= this->jh_flags_[i].reg == 3 && !warn_from_pin;

  uint16_t value[4]{0, 0, 0, 0};
  if (this->jh_reads_reg_[0])
    value[0] = this->read16_(ATM90E32_REGISTER_EMMSTATE0);
  if (this->jh_reads_reg_[1])
    value[1] = this->read16_(ATM90E32_REGISTER_EMMSTATE1);
  if (read_crc)
    value[2] = this->read16_(ATM90E32_REGISTER_CRCERRSTATUS);
  // WarnOut is the OR of the internal and the configuration CRC errors (Figure-20); without its
  // pin, the same two bits of CRCErrStatus stand in for it.
  value[3] = warn_from_pin ? (this->jh_warnout_pin_->digital_read() ? 1 : 0) : ((value[2] & 0x0003) != 0 ? 1 : 0);

  for (uint8_t i = 0; i < this->jh_flag_count_; i++) {
    const auto &flag = this->jh_flags_[i];
    flag.sensor->publish_state((value[flag.reg] & flag.mask) != 0);
  }
}
#endif

}  // namespace esphome::atm90e32
