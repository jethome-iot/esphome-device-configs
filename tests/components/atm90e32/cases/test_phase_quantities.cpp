// The per-phase quantities the copy adds, read from the registers the datasheet gives and
// scaled as it says (Atmel-46003, 5.5 and 5.6).

#include <gtest/gtest.h>

#include "common.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::atm90e32::testing {
namespace {

float published(sensor::Sensor &s) { return s.get_state(); }

TEST(PhaseQuantities, VoltageAnglesFollowTheChipWithinPlusMinus180) {
  Access access;
  sensor::Sensor a, b, c;
  access.component.set_voltage_phase_angle_sensor(0, &a);
  access.component.set_voltage_phase_angle_sensor(1, &b);
  access.component.set_voltage_phase_angle_sensor(2, &c);
  access.chip.set(ATM90E32_REGISTER_UANGLEA, 0);
  access.chip.set(ATM90E32_REGISTER_UANGLEB, 2400);  // 240.0 degrees
  access.chip.set(ATM90E32_REGISTER_UANGLEC, 1201);  // 120.1 degrees

  for (uint8_t phase = 0; phase < 3; ++phase)
    access.update_phase(phase);

  EXPECT_FLOAT_EQ(published(a), 0.0f);
  EXPECT_FLOAT_EQ(published(b), -120.0f);
  EXPECT_NEAR(published(c), 120.1f, 1e-4);
}

TEST(PhaseQuantities, PeakVoltageScalesByTheVoltageGainInEffect) {
  Access access;
  sensor::Sensor peak;
  access.component.set_peak_voltage_sensor(1, &peak);
  access.set_applied_gains(1, 39470, 48995);
  // 325.3 V peak: register = 325.3 * 100 * 8192 / 39470.
  access.chip.set(ATM90E32_REGISTER_UPEAKB, 6752);

  access.update_phase(1);

  EXPECT_NEAR(published(peak), 6752.0f * 39470.0f / 819200.0f, 1e-3);
}

TEST(PhaseQuantities, ANegativePeakReadsAsItsMagnitude) {
  Access access;
  sensor::Sensor peak;
  access.component.set_peak_voltage_sensor(0, &peak);
  access.set_applied_gains(0, 8192, 0);
  access.chip.set(ATM90E32_REGISTER_UPEAKA, static_cast<uint16_t>(-1000));

  access.update_phase(0);

  EXPECT_FLOAT_EQ(published(peak), 10.0f);
}

TEST(PhaseQuantities, FundamentalPowerIsTheSigned32BitPairAt0_00032W) {
  Access access;
  sensor::Sensor power;
  access.component.set_fundamental_power_sensor(2, &power);
  const int32_t raw = -3125000;  // -1000 W
  access.chip.set(ATM90E32_REGISTER_PMEANAF + 2, static_cast<uint16_t>(static_cast<uint32_t>(raw) >> 16));
  access.chip.set(ATM90E32_REGISTER_PMEANAFLSB + 2, static_cast<uint16_t>(raw));

  access.update_phase(2);

  EXPECT_NEAR(published(power), -1000.0f, 0.01f);
}

TEST(PhaseQuantities, EnergiesAccumulateWhatEachClearOnReadRegisterHeld) {
  Access access;
  sensor::Sensor forward, reverse, apparent;
  access.component.set_forward_reactive_energy_sensor(0, &forward);
  access.component.set_reverse_reactive_energy_sensor(0, &reverse);
  access.component.set_apparent_energy_sensor(0, &apparent);

  access.chip.set(ATM90E32_REGISTER_RPENERGYA, 320);  // 1 varh
  access.chip.set(ATM90E32_REGISTER_RNENERGYA, 32);
  access.chip.set(ATM90E32_REGISTER_SENERGYA, 640);
  access.update_phase(0);
  access.chip.set(ATM90E32_REGISTER_RPENERGYA, 320);
  access.update_phase(0);

  EXPECT_FLOAT_EQ(published(forward), 2.0f);
  EXPECT_FLOAT_EQ(published(reverse), 0.1f);
  EXPECT_FLOAT_EQ(published(apparent), 2.0f);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_SENERGYA), 0);
}

TEST(PhaseQuantities, FundamentalAndHarmonicEnergiesReadTheirOwnRegisters) {
  Access access;
  sensor::Sensor ff, rf, fh, rh;
  access.component.set_forward_fundamental_energy_sensor(1, &ff);
  access.component.set_reverse_fundamental_energy_sensor(1, &rf);
  access.component.set_forward_harmonic_energy_sensor(1, &fh);
  access.component.set_reverse_harmonic_energy_sensor(1, &rh);
  access.chip.set(ATM90E32_REGISTER_APENERGYBF, 3200);
  access.chip.set(ATM90E32_REGISTER_ANENERGYBF, 320);
  access.chip.set(ATM90E32_REGISTER_APENERGYBH, 32);
  access.chip.set(ATM90E32_REGISTER_ANENERGYBH, 64);

  access.update_phase(1);

  EXPECT_FLOAT_EQ(ff.get_state(), 10.0f);
  EXPECT_FLOAT_EQ(rf.get_state(), 1.0f);
  EXPECT_FLOAT_EQ(fh.get_state(), 0.1f);
  EXPECT_FLOAT_EQ(rh.get_state(), 0.2f);
}

TEST(PhaseQuantities, NothingIsReadForASensorThatIsNotConfigured) {
  Access access;
  const size_t before = access.chip.reads();

  access.update_phase(0);

  EXPECT_EQ(access.chip.reads(), before);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
