// The copy without its binary_sensor platform: no USE_BINARY_SENSOR, so the status flags and the
// pins' service are compiled out, and the added quantities still run.

#include <gtest/gtest.h>

#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/spi/spi.h"

namespace esphome::atm90e32::testing {
namespace {

#ifdef USE_BINARY_SENSOR
#error "this suite must build without the binary_sensor platform"
#endif

class CountingPin : public GPIOPin {
 public:
  int reads{0};
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_INPUT; }
  bool digital_read() override {
    this->reads++;
    return true;
  }
  void digital_write(bool value) override {}
  size_t dump_summary(char *buffer, size_t len) const override {
    if (len > 0)
      buffer[0] = '\0';
    return 0;
  }
};

// MeterEn reads 1, every other register 0x0100: enough for update() to go on and publish.
class Chip : public spi::HostSPITarget {
 public:
  void select(bool selected) override { this->index_ = 0; }
  uint8_t transfer(uint8_t mosi) override {
    if (this->index_ == 1)
      this->address_ = mosi;
    const uint8_t index = this->index_++;
    if (index == 2)
      return this->address_ == 0x00 ? 0x00 : 0x01;
    if (index == 3)
      return this->address_ == 0x00 ? 0x01 : 0x00;
    return 0;
  }

 protected:
  uint8_t index_{0};
  uint8_t address_{0};
};

TEST(NoFlags, TheAddedQuantitiesPublishAndTheIrqPinIsNotRead) {
  ATM90E32Component component;
  spi::NullPin cs;
  CountingPin irq0;
  Chip chip;
  sensor::Sensor neutral, angle;
  component.set_cs_pin(&cs);
  component.set_host_target(&chip);
  component.set_irq0_pin(&irq0);
  component.set_neutral_current_sensor(&neutral);
  component.set_voltage_phase_angle_sensor(0, &angle);

  component.update();
  component.loop();
  component.dump_config();

  EXPECT_FLOAT_EQ(neutral.get_state(), 0.256f);  // 0x0100 mA
  EXPECT_FLOAT_EQ(angle.get_state(), 25.6f);     // 0x0100 tenths of a degree
  EXPECT_EQ(irq0.reads, 0);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
