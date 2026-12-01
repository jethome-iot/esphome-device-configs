// The copy over the fake chip as it is: the frames its bus helpers clock and what its setup
// leaves in the registers, so later changes are measured against upstream's behaviour.

#include <gtest/gtest.h>

#include "common.h"

namespace esphome::atm90e32::testing {
namespace {

TEST(Bus, AWriteThenAReadRoundTripsThroughTheChip) {
  Access access;
  access.chip.set(FakeATM90E32::CFGREGACCEN, FakeATM90E32::UNLOCK);

  access.write16(ATM90E32_REGISTER_UGAINA, 0xABCD);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINA), 0xABCD);
  EXPECT_EQ(access.read16(ATM90E32_REGISTER_UGAINA), 0xABCD);
  EXPECT_EQ(access.chip.reg(FakeATM90E32::LASTSPIDATA), 0xABCD);
}

TEST(Bus, TheTenBitAddressReachesTheChip) {
  Access access;
  access.chip.set(0x3FF, 0x1234);

  EXPECT_EQ(access.read16(0x3FF), 0x1234);
}

TEST(Bus, AnEnergyRegisterClearsWhenRead) {
  Access access;
  access.chip.set(ATM90E32_REGISTER_APENERGYA, 320);

  EXPECT_EQ(access.read16(ATM90E32_REGISTER_APENERGYA), 320);
  EXPECT_EQ(access.read16(ATM90E32_REGISTER_APENERGYA), 0);
}

TEST(Setup, EnablesMeteringAndLeavesTheConfigurationLocked) {
  Access access;
  for (uint8_t phase = 0; phase < 3; ++phase) {
    access.component.set_volt_gain(phase, 39470);
    access.component.set_ct_gain(phase, 48995);
  }
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);

  access.configure_chip();

  ASSERT_FALSE(access.component.is_failed());
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_METEREN), 1);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE0), 0x0087);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1), 0x2A);
  for (uint8_t phase = 0; phase < 3; ++phase) {
    EXPECT_EQ(access.chip.reg(access.component.voltage_gain_registers[phase]), 39470);
    EXPECT_EQ(access.chip.reg(access.component.current_gain_registers[phase]), 48995);
  }
  EXPECT_EQ(access.chip.reg(FakeATM90E32::CFGREGACCEN), 0);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
