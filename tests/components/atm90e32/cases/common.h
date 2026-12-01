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

  ATM90E32Component component;
  testing::FakeATM90E32 chip;

 protected:
  spi::NullPin cs_;
};

namespace testing {
using Access = ATM90E32CalibrationTestAccess;
}  // namespace testing

}  // namespace esphome::atm90e32
