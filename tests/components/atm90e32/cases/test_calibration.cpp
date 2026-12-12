// The calibration and input registers the copy writes at setup (Atmel-46003, pp. 42-43, 51-58).

#include <gtest/gtest.h>

#include "common.h"

namespace esphome::atm90e32::testing {
namespace {

void configure(Access &access, int line_freq = 50) {
  for (uint8_t phase = 0; phase < 3; ++phase) {
    access.component.set_volt_gain(phase, 39470);
    access.component.set_ct_gain(phase, 48995);
  }
  access.component.set_line_freq(line_freq);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);  // upstream's 4X on every input
  access.configure_chip();
}

bool written(const Access &access, uint16_t address) {
  for (const auto &w : access.chip.writes()) {
    if (w.address == address)
      return true;
  }
  return false;
}

TEST(Calibration, NothingConfiguredWritesNoneOfTheRegisters) {
  Access access;
  configure(access);

  for (uint16_t address :
       {ATM90E32_REGISTER_CHANNELMAPI, ATM90E32_REGISTER_CHANNELMAPU, ATM90E32_REGISTER_PHIA, ATM90E32_REGISTER_PQGAINA,
        ATM90E32_REGISTER_POFFSETAF, ATM90E32_REGISTER_PGAINAF, ATM90E32_REGISTER_PHIAIRMS01,
        ATM90E32_REGISTER_GAINAIRMS01, ATM90E32_REGISTER_UGAINTAB, ATM90E32_REGISTER_F0, ATM90E32_REGISTER_LOGIRMS0}) {
    SCOPED_TRACE(address);
    EXPECT_FALSE(written(access, address));
  }
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1), 0x2A);
}

TEST(Calibration, PhaseCompensationIsInCyclesOf2048MHzWithBit15ForTheVoltage) {
  EXPECT_EQ(ATM90E32Component::phase_compensation_register(0.5f, 50), 57);  // 0.5 / 0.008789
  EXPECT_EQ(ATM90E32Component::phase_compensation_register(-0.5f, 50), 0x8000 | 57);
  EXPECT_EQ(ATM90E32Component::phase_compensation_register(0.5f, 60), 47);  // 0.5 / 0.010547
  EXPECT_EQ(ATM90E32Component::phase_compensation_register(0.0f, 50), 0);
  EXPECT_EQ(ATM90E32Component::phase_compensation_register(10.0f, 50), 255);  // clamped to the field
}

TEST(Calibration, EachPhaseRegisterGetsItsOwnValue) {
  Access access;
  access.component.set_phase_compensation(0, 0.5f);
  access.component.set_phase_compensation(2, -0.25f);
  access.component.set_energy_gain(1, -1234);
  access.component.set_fundamental_power_offset(2, -7);
  access.component.set_fundamental_power_gain(0, 300);

  configure(access);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), 57);
  EXPECT_FALSE(written(access, ATM90E32_REGISTER_PHIB));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIC), 0x8000 | 28);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PQGAINB), static_cast<uint16_t>(-1234));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_POFFSETCF), static_cast<uint16_t>(-7));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PGAINAF), 300);
  EXPECT_EQ(access.chip.reg(FakeATM90E32::CFGREGACCEN), 0);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

TEST(Calibration, APhasePgaGoesToTheInputItReads) {
  Access access;
  access.component.set_pga_code(1, 0);       // phase B at 1X, on its default input I1
  access.component.set_current_input(2, 0);  // phase C reads I0 ...
  access.component.set_current_input(0, 2);  // ... and phase A reads I2
  access.component.set_pga_code(0, 1);       // phase A at 2X: input I2

  configure(access);

  // Inputs I0..I2 at bits 1:0, 3:2, 5:4: I0 keeps upstream's 4X, I1 1X, I2 2X.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1), (1 << 4) | (0 << 2) | 2);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_CHANNELMAPI), (0 << 8) | (1 << 4) | 2);
}

TEST(Calibration, TheVoltageMapKeepsTheDefaultForPhasesLeftOut) {
  Access access;
  access.component.set_voltage_input(1, 3);  // phase B voltage: fixed zero

  configure(access);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_CHANNELMAPU), 0x0634);
  EXPECT_FALSE(written(access, ATM90E32_REGISTER_CHANNELMAPI));
}

TEST(Calibration, SegmentAndTemperatureCompensationPackTheirBytes) {
  Access access;
  access.component.set_segment_compensation(1, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66);
  access.component.set_voltage_temperature_compensation(1, 0xB0);
  access.component.set_voltage_temperature_compensation(2, 0xC0);
  access.component.set_compensation_reference(6000, -5, 100, 80, 12);

  configure(access, 60);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIBIRMS01), 0x2211);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIBIRMS2), 0x33);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_GAINBIRMS01), 0x5544);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_GAINBIRMS2), 0x66);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINTAB), 0xB000);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINTC), 0xC0);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_F0), 6000);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_T0), 0xFB);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_LOGIRMS0), 100);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_LOGIRMS1), 80);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIFREQCOMP), 12);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
