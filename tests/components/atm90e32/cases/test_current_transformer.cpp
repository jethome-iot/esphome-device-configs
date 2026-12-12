// A phase's current transformer: the gain and PGA its turns call for, at setup and at run time.

#include <gtest/gtest.h>

#include "common.h"
#include "esphome/components/atm90e32/automation.h"

namespace esphome::atm90e32::testing {
namespace {

using C = ATM90E32Component;
constexpr uint8_t AUTO = C::PGA_AUTO;

// The PM380: gain_ct 48995 for ZEMCTK05 3000:1 at 4X, 4.8 ohm burden, PGA sized for 100 A.
bool gain_for(float turns, uint8_t pga, uint16_t &gain, uint8_t &code) {
  return C::current_transformer_gain(48995, 3000, 2, 4.8f, 100.0f, turns, pga, gain, code);
}

TEST(CurrentTransformer, AutoPicksTheHighestPgaTheDesignCurrentAndTheGainAllow) {
  uint16_t gain;
  uint8_t code;
  ASSERT_TRUE(gain_for(3000, AUTO, gain, code));  // 100 A / 3000 x 4.8 ohm x 4 = 640 mV
  EXPECT_EQ(code, 2);
  EXPECT_EQ(gain, 48995);
  ASSERT_TRUE(gain_for(2000, AUTO, gain, code));  // 4X would take 960 mV: 2X
  EXPECT_EQ(code, 1);
  EXPECT_EQ(gain, 65327);
  ASSERT_TRUE(gain_for(1000, AUTO, gain, code));
  EXPECT_EQ(code, 0);
  EXPECT_EQ(gain, 65327);
  EXPECT_FALSE(gain_for(6000, AUTO, gain, code));  // 4X needs a gain past 16 bits
}

TEST(CurrentTransformer, AManualPgaIsTakenWhenItsGainFits) {
  uint16_t gain;
  uint8_t code;
  ASSERT_TRUE(gain_for(3000, 2, gain, code));
  EXPECT_EQ(gain, 48995);
  EXPECT_FALSE(gain_for(6000, 2, gain, code));  // 97990: past 16 bits at any manual PGA it is set to
  ASSERT_TRUE(gain_for(1500, 2, gain, code));   // manual skips the ADC range check
  EXPECT_EQ(gain, 24498);
  EXPECT_FALSE(gain_for(3000, 1, gain, code));  // 2X: 97990
  EXPECT_FALSE(gain_for(3000, 3, gain, code));  // not a code
}

TEST(CurrentTransformer, NonsenseTurnsGiveNoGain) {
  uint16_t gain;
  uint8_t code;
  EXPECT_FALSE(gain_for(0, AUTO, gain, code));
  EXPECT_FALSE(gain_for(-5, 2, gain, code));
  EXPECT_FALSE(gain_for(NAN, 2, gain, code));
  EXPECT_FALSE(C::current_transformer_gain(48995, 3000, 2, 0.0f, 100.0f, 3000, AUTO, gain, code));
}

void configure(Access &access) {
  for (uint8_t phase = 0; phase < 3; ++phase) {
    access.component.set_volt_gain(phase, 39470);
    access.component.set_ct_gain(phase, 48995);
  }
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);
  access.configure_chip();
}

TEST(CurrentTransformer, SetupWritesTheGainPgaAndPhaseTheTransformerCallsFor) {
  Access access;
  access.component.set_phase_compensation(0, 0.2f);
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 2000, 0.1f, AUTO);

  configure(access);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 65327);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE1) & 0x3, 1);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), C::phase_compensation_register(0.3f, 50));
  // Phase B has no transformer: upstream's gain and PGA.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINB), 48995);
  EXPECT_EQ((access.chip.reg(ATM90E32_REGISTER_MMODE1) >> 2) & 0x3, 2);
}

TEST(CurrentTransformer, ATransformerNoPgaFitsKeepsGainCt) {
  Access access;
  access.component.set_current_transformer_model(1, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(1, 6000, 0, AUTO);

  configure(access);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINB), 48995);
}

TEST(CurrentTransformer, ARunTimeChangeRederivesFromTheReference) {
  Access access;
  access.component.set_current_transformer_model(2, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(2, 3000, 0, AUTO);
  configure(access);

  EXPECT_TRUE(access.component.apply_current_transformer(2, 2000, -0.1f, AUTO));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINC), 65327);
  EXPECT_EQ((access.chip.reg(ATM90E32_REGISTER_MMODE1) >> 4) & 0x3, 1);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIC), C::phase_compensation_register(-0.1f, 50));

  // And back: the reference, not the gain of the moment, is what it scales from.
  EXPECT_TRUE(access.component.apply_current_transformer(2, 3000, 0, AUTO));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINC), 48995);
  const auto setting = access.component.get_current_transformer(2);
  EXPECT_EQ(setting.turns, 3000);
  EXPECT_EQ(setting.pga, AUTO);
}

TEST(CurrentTransformer, ARefusedChangeWritesNothingAndKeepsTheSetting) {
  Access access;
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0, AUTO);
  configure(access);
  access.chip.clear_writes();

  EXPECT_FALSE(access.component.apply_current_transformer(0, 6000, 0, AUTO));
  EXPECT_FALSE(access.component.apply_current_transformer(1, 3000, 0, AUTO));  // no transformer
  EXPECT_TRUE(access.chip.writes().empty());
  EXPECT_EQ(access.component.get_current_transformer(0).turns, 3000);
}

TEST(CurrentTransformer, AChangeThatLeavesNoRoomForTheCurrentPeakIsRefused) {
  Access access;
  access.component.set_threshold_current_peak_a(60.0f);
  // Phase A alone carries a current gain: the others set none, so OITh follows phase A's.
  access.component.set_ct_gain(0, 48995);
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0, 2);
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);
  access.configure_chip();
  access.chip.clear_writes();

  // 1000 turns at 4X: gain 16332, room for about 46 A.
  EXPECT_FALSE(access.component.apply_current_transformer(0, 1000, 0, 2));
  EXPECT_TRUE(access.chip.writes().empty());
  EXPECT_TRUE(access.component.apply_current_transformer(0, 2500, 0, 2));
}

TEST(CurrentTransformer, CanApplyAnswersAsApplyWouldAndWritesNothing) {
  Access access;
  access.component.set_threshold_current_peak_a(60.0f);
  access.component.set_ct_gain(0, 48995);
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0, 2);
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);
  access.configure_chip();
  access.chip.clear_writes();

  struct Case {
    uint8_t phase;
    float turns;
    float shift;
    uint8_t pga;
  };
  const Case refused[] = {
      {0, 6000, 0, AUTO},  // no PGA gives a 16-bit gain
      {0, 1000, 0, 2},     // no room for the current peak
      {0, 3000, 3.0f, 2},  // past what PhiX can delay
      {0, 3000, 0, 3},     // not a PGA
      {1, 3000, 0, 2},     // no transformer
  };
  for (const Case &c : refused)
    EXPECT_FALSE(access.component.can_apply_current_transformer(c.phase, c.turns, c.shift, c.pga)) << c.turns;
  EXPECT_TRUE(access.component.can_apply_current_transformer(0, 2500, 0.5f, 2));
  EXPECT_TRUE(access.chip.writes().empty());
  EXPECT_EQ(access.component.get_current_transformer(0).turns, 3000);

  // apply_current_transformer() refuses exactly these, and takes the one that passes.
  for (const Case &c : refused)
    EXPECT_FALSE(access.component.apply_current_transformer(c.phase, c.turns, c.shift, c.pga)) << c.turns;
  EXPECT_TRUE(access.chip.writes().empty());
  EXPECT_TRUE(access.component.apply_current_transformer(0, 2500, 0.5f, 2));

  // A chip that failed setup takes nothing.
  access.component.mark_failed();
  EXPECT_FALSE(access.component.can_apply_current_transformer(0, 2500, 0.5f, 2));
}

TEST(CurrentTransformer, TheAdcEdgeFallsWhereTheBuildPutsIt) {
  // 3.6f x 200 / 1000 is just under 0.72: 1X fits, as the build's check found with float inputs.
  uint16_t gain;
  uint8_t code;
  ASSERT_TRUE(C::current_transformer_gain(16000, 1000, 0, 3.6f, 200.0f, 1000, AUTO, gain, code));
  EXPECT_EQ(code, 0);
  EXPECT_EQ(gain, 16000);
}

TEST(CurrentTransformer, AHalfRoundsAwayFromZeroAsTheBuildDoes) {
  uint16_t gain;
  uint8_t code;
  ASSERT_TRUE(C::current_transformer_gain(27961, 3000, 2, 0, 0, 1500, 2, gain, code));
  EXPECT_EQ(gain, 13981);
}

TEST(CurrentTransformer, AChangeWrittenButNotReadBackIsTheSettingFromThenOn) {
  Access access;
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0, 2);
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_PHIA);

  EXPECT_FALSE(access.component.apply_current_transformer(0, 2500, 0.5f, 2));

  // Gain and PGA went in; a later shift-only change derives from 2500 turns, not 3000.
  EXPECT_EQ(access.component.get_current_transformer(0).turns, 2500);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 40829);
}

TEST(CurrentTransformer, SetCalibrationOnATransformerPhaseMovesTheBoardPhaseOnly) {
  Access access;
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0.1f, 2);
  configure(access);
  C::JetHomeCalibrationUpdate update;
  update.phase_degrees = 0.2f;

  EXPECT_TRUE(access.component.apply_phase_calibration(0, update));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), C::phase_compensation_register(0.3f, 50));

  // A later transformer change keeps the new board phase under its shift.
  EXPECT_TRUE(access.component.apply_current_transformer(0, 3000, 0.05f, 2));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), C::phase_compensation_register(0.25f, 50));
}

TEST(CurrentTransformer, SetCalibrationCannotTakeTheGainOrPgaFromTheTransformer) {
  Access access;
  access.component.set_current_transformer_model(1, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(1, 3000, 0, AUTO);
  configure(access);
  access.chip.clear_writes();
  C::JetHomeCalibrationUpdate gain;
  gain.current_gain = 20000;
  C::JetHomeCalibrationUpdate pga;
  pga.pga = 0;

  EXPECT_FALSE(access.component.apply_phase_calibration(1, gain));
  EXPECT_FALSE(access.component.apply_phase_calibration(1, pga));
  EXPECT_TRUE(access.chip.writes().empty());
}

TEST(CurrentTransformer, TheCurrentPeakCheckTakesTheHighestGainOfEveryPhase) {
  Access access;
  access.component.set_threshold_current_peak_a(60.0f);
  // Phase B runs 48995, room for about 139 A: phase A may go low as long as B stays highest.
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0, 2);
  configure(access);

  EXPECT_TRUE(access.component.apply_current_transformer(0, 1000, 0, 2));  // A at 16332
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 16332);
}

TEST(CurrentTransformer, AFailedReadbackOnATransformerPhaseReloadsItsGain) {
  Access access;
  access.component.set_current_transformer_model(2, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(2, 3000, 0, 2);
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_IGAINC);
  access.chip.set(ATM90E32_REGISTER_IPEAKC, 1000);

  EXPECT_FALSE(access.component.apply_current_transformer(2, 2500, 0, 2));

  EXPECT_NEAR(access.peak_current(2), 1000.0f * 48995.0f / 8192000.0f, 1e-4);
}

TEST(CurrentTransformer, TheActionKeepsWhatItLeavesOut) {
  Access access;
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0.05f, 2);
  configure(access);
  SetCurrentTransformerAction<> action;
  action.set_parent(&access.component);
  action.set_phase(0);
  action.set_turns(+[]() -> float { return 2500.0f; });

  action.play_complex();

  const auto setting = access.component.get_current_transformer(0);
  EXPECT_EQ(setting.turns, 2500);
  EXPECT_FLOAT_EQ(setting.phase_shift, 0.05f);
  EXPECT_EQ(setting.pga, 2);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 40829);  // 48995 x 2500 / 3000
}

}  // namespace
}  // namespace esphome::atm90e32::testing
