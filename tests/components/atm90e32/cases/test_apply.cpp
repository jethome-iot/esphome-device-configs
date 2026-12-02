// Run-time writes of one phase's gains and calibration: apply_phase_calibration() and the
// atm90e32.set_calibration action over it.

#include <gtest/gtest.h>

#include "common.h"
#include "esphome/components/atm90e32/automation.h"

namespace esphome::atm90e32::testing {
namespace {

using Update = ATM90E32Component::JetHomeCalibrationUpdate;

void configure(Access &access) {
  for (uint8_t phase = 0; phase < 3; ++phase) {
    access.component.set_volt_gain(phase, 39470);
    access.component.set_ct_gain(phase, 48995);
  }
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);
  access.component.set_threshold_voltage_sag_v(180.0f);
  access.component.set_threshold_voltage_peak_v(260.0f);
  access.configure_chip();
  access.chip.clear_writes();
}

TEST(Apply, GainsAndCalibrationGoToTheChipUnderOneUnlock) {
  Access access;
  configure(access);
  access.component.set_threshold_phase_loss_v(100.0f);
  Update update;
  update.voltage_gain = 40000;
  update.current_gain = 30000;
  update.phase_degrees = 0.5f;
  update.energy_gain = -50;
  update.pga = 1;

  EXPECT_TRUE(access.component.apply_phase_calibration(1, update));

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINB), 40000);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINB), 30000);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIB), 57);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PQGAINB), static_cast<uint16_t>(-50));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1), 0x2A & ~(0x3 << 2) | (1 << 2));
  // The thresholds follow the gains: the sag level at the lowest voltage gain is still 39470.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_SAGTH),
            ATM90E32Component::calculate_voltage_threshold_from_volts(180.0f, 39470));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_OVTH),
            ATM90E32Component::calculate_voltage_threshold_from_volts(260.0f, 40000));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHASELOSSTH),
            ATM90E32Component::calculate_voltage_threshold_from_volts(100.0f, 39470));
  EXPECT_EQ(access.chip.reg(FakeATM90E32::CFGREGACCEN), 0);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
  // Phase A was not touched.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINA), 39470);
  EXPECT_FALSE(access.chip.reg(ATM90E32_REGISTER_PHIA));
}

TEST(Apply, AnUpdateKeepsWhatItLeavesOut) {
  Access access;
  access.component.set_phase_compensation(0, -0.25f);
  configure(access);
  Update update;
  update.energy_gain = 7;

  EXPECT_TRUE(access.component.apply_phase_calibration(0, update));

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), 0x8000 | 28);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PQGAINA), 7);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINA), 39470);
}

TEST(Apply, ARegisterThatDoesNotTakeTheWriteFailsTheApply) {
  Access access;
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_PHIC);
  Update update;
  update.phase_degrees = 1.0f;

  EXPECT_FALSE(access.component.apply_phase_calibration(2, update));
  EXPECT_EQ(access.chip.reg(FakeATM90E32::CFGREGACCEN), 0);
}

TEST(Apply, AGainThatDoesNotTakeFailsTheApply) {
  Access access;
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_IGAINA);
  Update update;
  update.current_gain = 20000;

  EXPECT_FALSE(access.component.apply_phase_calibration(0, update));
}

TEST(Apply, APgaUpdateReachesEveryPhaseOnTheSameInput) {
  Access access;
  access.component.set_current_input(1, 0);  // phase B reads I0, as phase A does
  access.component.set_pga_code(0, 1);
  access.component.set_pga_code(1, 1);
  configure(access);
  Update update;
  update.pga = 0;

  EXPECT_TRUE(access.component.apply_phase_calibration(0, update));

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1) & 0x3, 0);
  // A later write for phase B does not bring its old PGA back.
  Update other;
  other.energy_gain = 1;
  EXPECT_TRUE(access.component.apply_phase_calibration(1, other));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1) & 0x3, 0);
}

TEST(Apply, AGainThatDoesNotTakeLeavesThePeakScaledByTheChipsGain) {
  Access access;
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_IGAINA);
  access.chip.set(ATM90E32_REGISTER_IPEAKA, 1000);
  Update update;
  update.current_gain = 20000;

  EXPECT_FALSE(access.component.apply_phase_calibration(0, update));

  EXPECT_NEAR(access.peak_current(0), 1000.0f * 48995.0f / 8192000.0f, 1e-4);
  EXPECT_EQ(access.chip.reg(FakeATM90E32::CFGREGACCEN), 0);  // locked again all the same
}

TEST(Apply, AnUnknownPgaCodeIsRefusedBeforeAnyWrite) {
  Access access;
  configure(access);
  Update update;
  update.pga = 3;
  update.energy_gain = 9;

  EXPECT_FALSE(access.component.apply_phase_calibration(0, update));
  EXPECT_TRUE(access.chip.writes().empty());
}

TEST(Apply, AFailedGainOnAnotherPhaseIsReconciledToo) {
  Access access;
  configure(access);
  // Phase B's cache drifts from its register (as a calibration whose write failed would leave
  // it), and its register does not take the rewrite of all three phases.
  access.set_applied_gains(1, 39470, 41000);
  access.chip.stick(ATM90E32_REGISTER_IGAINB);
  access.chip.set(ATM90E32_REGISTER_IPEAKB, 1000);
  Update update;
  update.current_gain = 30000;

  EXPECT_FALSE(access.component.apply_phase_calibration(0, update));

  EXPECT_NEAR(access.peak_current(1), 1000.0f * 48995.0f / 8192000.0f, 1e-4);
}

TEST(Apply, AThresholdThatDoesNotTakeTheRewriteFailsTheApply) {
  // Each gain moves the threshold it is paired with: SagTh and PhaseLossTh follow the lowest
  // voltage gain, OVTh the highest, OITh the highest current gain.
  struct Case {
    uint16_t address;
    optional<uint16_t> voltage_gain;
    optional<uint16_t> current_gain;
  };
  const Case cases[] = {
      {ATM90E32_REGISTER_SAGTH, 30000, {}},
      {ATM90E32_REGISTER_PHASELOSSTH, 30000, {}},
      {ATM90E32_REGISTER_OVTH, 45000, {}},
      {ATM90E32_REGISTER_OITH, {}, 60000},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.address);
    Access access;
    access.component.set_threshold_phase_loss_v(100.0f);
    access.component.set_threshold_current_peak_a(5.0f);
    configure(access);
    access.chip.stick(c.address);
    Update update;
    update.voltage_gain = c.voltage_gain;
    update.current_gain = c.current_gain;

    EXPECT_FALSE(access.component.apply_phase_calibration(1, update));
  }
}

TEST(Apply, AGainUpdateWhoseThresholdsTakeReportsSuccess) {
  Access access;
  access.component.set_threshold_phase_loss_v(100.0f);
  access.component.set_threshold_neutral_current_a(10.0f);
  configure(access);
  Update update;
  update.voltage_gain = 30000;

  EXPECT_TRUE(access.component.apply_phase_calibration(1, update));
}

TEST(Apply, APhaseCompensationPastTheLinesCeilingIsRefused) {
  Access access;
  configure(access);  // 50 Hz: 2.241 degrees
  for (float degrees : {2.3f, -2.3f, NAN}) {
    SCOPED_TRACE(degrees);
    Update update;
    update.phase_degrees = degrees;
    update.energy_gain = 9;

    EXPECT_FALSE(access.component.apply_phase_calibration(0, update));
    EXPECT_TRUE(access.chip.writes().empty());
  }
}

TEST(Apply, APgaForAPhaseOnANonCurrentInputIsRefused) {
  Access access;
  access.component.set_current_input(2, 3);  // fixed zero
  configure(access);
  Update update;
  update.pga = 1;

  EXPECT_FALSE(access.component.apply_phase_calibration(2, update));
  EXPECT_TRUE(access.chip.writes().empty());
}

TEST(Apply, GainsAreRefusedWhileUpstreamsGainCalibrationOwnsThem) {
  Access access;
  configure(access);
  access.component.set_enable_gain_calibration(true);
  Update update;
  update.current_gain = 20000;

  EXPECT_FALSE(access.component.apply_phase_calibration(0, update));
  EXPECT_TRUE(access.chip.writes().empty());

  // The calibration registers are not upstream's: those still go.
  Update calibration;
  calibration.energy_gain = 3;
  EXPECT_TRUE(access.component.apply_phase_calibration(0, calibration));
}

TEST(Apply, AFailedComponentWritesNothing) {
  Access access;
  configure(access);
  access.component.mark_failed();
  Update update;
  update.energy_gain = 9;

  EXPECT_FALSE(access.component.apply_phase_calibration(0, update));
  EXPECT_TRUE(access.chip.writes().empty());
}

TEST(Apply, APhasePastCIsRefused) {
  Access access;
  configure(access);
  Update update;
  update.energy_gain = 9;

  EXPECT_FALSE(access.component.apply_phase_calibration(3, update));
  EXPECT_TRUE(access.chip.writes().empty());
}

TEST(Action, SetCalibrationWritesTheFieldsItHas) {
  Access access;
  configure(access);
  SetCalibrationAction<> action;
  action.set_parent(&access.component);
  action.set_phase(2);
  // Codegen hands a templatable field a function, constant or lambda alike.
  action.set_gain_ct(+[]() -> uint16_t { return 25000; });
  action.set_phase_compensation(+[]() -> float { return -0.5f; });

  action.play_complex();

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINC), 25000);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIC), 0x8000 | 57);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINC), 39470);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
