// The marked calls in upstream's loop() and update(): the added quantities, flags and pins run
// through the component's own entry points, not only through the test seam.

#include <gtest/gtest.h>

#include "common.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/hal.h"

namespace esphome::atm90e32::testing {
namespace {

TEST(Hooks, AnUpdateThenALoopPublishesTheAddedQuantities) {
  Access access;
  sensor::Sensor angle_b, neutral;
  access.component.set_voltage_phase_angle_sensor(1, &angle_b);
  access.component.set_neutral_current_sensor(&neutral);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  access.chip.set(ATM90E32_REGISTER_UANGLEB, 2400);
  access.chip.set(ATM90E32_REGISTER_IRMSN, 1500);

  access.component.update();
  access.component.loop();

  EXPECT_FLOAT_EQ(angle_b.get_state(), -120.0f);
  EXPECT_FLOAT_EQ(neutral.get_state(), 1.5f);
}

TEST(Hooks, ALoopWithoutAnUpdateReadsNothing) {
  Access access;
  sensor::Sensor neutral;
  access.component.set_neutral_current_sensor(&neutral);
  const size_t before = access.chip.reads();

  access.component.loop();

  EXPECT_EQ(access.chip.reads(), before);
  EXPECT_FALSE(neutral.has_state());
}

TEST(Hooks, AnUpdateReadsTheStatusFlags) {
  Access access;
  binary_sensor::BinarySensor neutral_over_current;
  access.component.add_status_flag(&neutral_over_current, 0, 1 << 7);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 7);

  access.component.update();

  EXPECT_TRUE(neutral_over_current.state);
}

TEST(Hooks, AnUpdateOfASilentChipPublishesNoFlags) {
  Access access;
  binary_sensor::BinarySensor neutral_over_current;
  access.component.add_status_flag(&neutral_over_current, 0, 1 << 7);
  access.chip.set(ATM90E32_REGISTER_METEREN, 0);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 7);

  access.component.update();

  EXPECT_FALSE(neutral_over_current.has_state());
}

TEST(Hooks, TheLoopServesAnAssertedIrq0) {
  Access access;
  FakePin irq0;
  binary_sensor::BinarySensor over_voltage_c;
  access.component.set_irq0_pin(&irq0);
  access.component.add_status_flag(&over_voltage_c, 0, 1 << 10);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 10);
  access.chip.set(ATM90E32_REGISTER_EMMINTSTATE0, 1 << 10);
  irq0.level = true;
  delay(101);

  access.component.loop();

  EXPECT_TRUE(over_voltage_c.state);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTSTATE0), 0);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
