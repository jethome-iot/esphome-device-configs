#pragma once

#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/components/spi/spi.h"
#include "fake_atm90e32.h"

namespace esphome::atm90e32 {

// Upstream's test seam: atm90e32.h befriends this name, so the cases reach the protected bus
// helpers and setup steps without the copy changing for them.
class ATM90E32CalibrationTestAccess {
 public:
  ATM90E32CalibrationTestAccess() {
    this->component.set_cs_pin(&this->cs_);
    this->component.set_host_target(&this->chip);
    this->component.set_instance_id("test");
  }

  uint16_t read16(uint16_t reg) { return this->component.read16_(reg); }
  void write16(uint16_t reg, uint16_t value) { this->component.write16_(reg, value); }
  void configure_chip() { this->component.configure_chip_(); }
  void update_phase(uint8_t phase) { this->component.update_jethome_phase_(phase); }
  void update_chip() { this->component.update_jethome_chip_(); }
  float peak_current(uint8_t phase) { return this->component.get_phase_peak_current_(phase); }
  void drain_energy() { this->component.drain_jethome_energy_(); }
  // The count behind the total forward active energy, to start a case near a boundary.
  uint64_t &total_forward_active_count() { return this->component.jh_chip_.forward_active_energy; }
  void loop_pins() { this->component.loop_jethome_(); }
  // As a gain calibration or its clear does: the new gains go to the chip with the thresholds.
  void write_gains(uint8_t phase, uint16_t voltage, uint16_t current) {
    this->set_applied_gains(phase, voltage, current);
    this->component.write_gains_to_registers_();
  }
#ifdef USE_BINARY_SENSOR
  void poll_status() { this->component.poll_jethome_status_(); }
#endif
  uint16_t voltage_gain(uint8_t phase) const { return this->component.gain_phase_[phase].voltage_gain; }
  uint16_t current_gain(uint8_t phase) const { return this->component.gain_phase_[phase].current_gain; }
  uint16_t ct_reference_gain(uint8_t phase) const { return this->component.jh_ct_[phase].reference_gain; }
  float ct_reference_turns(uint8_t phase) const { return this->component.jh_ct_[phase].reference_turns; }
  // The gains the component holds as written to the chip, as setup or a restore leaves them.
  void set_applied_gains(uint8_t phase, uint16_t voltage, uint16_t current) {
    this->component.gain_phase_[phase].voltage_gain = voltage;
    this->component.gain_phase_[phase].current_gain = current;
  }

  ATM90E32Component component;
  testing::FakeATM90E32 chip;

 protected:
  spi::NullPin cs_;
};

namespace testing {
using Access = ATM90E32CalibrationTestAccess;

// An input the case sets, as the chip's IRQ0 or WarnOut line would.
class FakePin : public GPIOPin {
 public:
  bool level{false};
  bool was_set_up{false};
  void setup() override { this->was_set_up = true; }
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_INPUT; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override {}
  size_t dump_summary(char *buffer, size_t len) const override {
    if (len > 0)
      buffer[0] = '\0';
    return 0;
  }
};
}  // namespace testing

}  // namespace esphome::atm90e32
