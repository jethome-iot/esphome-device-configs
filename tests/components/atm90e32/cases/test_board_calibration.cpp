// The measuring board's factory calibration written at run time: what each field reaches, what
// it leaves alone, and what it refuses before the first write.

#include <gtest/gtest.h>

#include "common.h"

namespace esphome::atm90e32::testing {
namespace {

using C = ATM90E32Component;
constexpr uint8_t AUTO = C::PGA_AUTO;

// A PM380: 39470 and 48995 for a 3000:1 transformer at 4X; phase A has that transformer, B and C
// none.
void configure(Access &access) {
  for (uint8_t phase = 0; phase < 3; ++phase) {
    access.component.set_volt_gain(phase, 39470);
    access.component.set_ct_gain(phase, 48995);
  }
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.component.set_pga_gain(0x2A);
  access.component.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
  access.component.set_current_transformer(0, 3000, 0.1f, AUTO);
  access.configure_chip();
}

// The station's: a gain of 31600 reads a 1000:1 transformer at 2X.
C::BoardCalibration station() {
  C::BoardCalibration cal;
  cal.current_scale = 1000;
  for (uint8_t p = 0; p < 3; p++) {
    cal.phase[p].pga = 1;
    cal.phase[p].voltage_gain = 39000 + p;
    cal.phase[p].current_gain = 31600;
  }
  return cal;
}

uint8_t pga(const Access &access, uint8_t phase) {
  return (access.chip.reg(ATM90E32_REGISTER_MMODE1) >> (2 * phase)) & 0x3;
}

TEST(BoardCalibration, APhaseWithoutATransformerTakesTheGainAndPgaAsGiven) {
  Access access;
  configure(access);

  ASSERT_TRUE(access.component.apply_board_calibration(station()));

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINB), 39001);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINB), 31600);
  EXPECT_EQ(pga(access, 1), 1);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINC), 31600);
  EXPECT_EQ(pga(access, 2), 1);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_CFGREGACCEN), 0);  // locked again
}

TEST(BoardCalibration, ATransformersGainDerivesFromTheBoardsAndKeepsDoingSo) {
  Access access;
  configure(access);

  ASSERT_TRUE(access.component.apply_board_calibration(station()));
  // 3000 turns, auto: 4X; 31600 x 3000 / 1000 x 2 / 4.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 47400);
  EXPECT_EQ(pga(access, 0), 2);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINA), 39000);

  ASSERT_TRUE(access.component.apply_current_transformer(0, 2000, 0.1f, AUTO));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 63200);  // 2X: 31600 x 2 x 2 / 2
  EXPECT_EQ(pga(access, 0), 1);
}

TEST(BoardCalibration, PhaseCyclesAreTheBoardsPhaseUnderTheTransformersShift) {
  Access access;
  configure(access);
  C::BoardCalibration cal;
  cal.phase[0].phase_cycles = -20;
  cal.phase[1].phase_cycles = -20;

  ASSERT_TRUE(access.component.apply_board_calibration(cal));

  // A: -20 cycles and 0.1 degrees, 11.38 cycles at 50 Hz: -8.62, so 9 cycles of voltage delay.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), 0x8000 | 9);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIB), 0x8000 | 20);
  // The board's phase stays under a later shift.
  ASSERT_TRUE(access.component.apply_current_transformer(0, 3000, 0.0f, AUTO));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), 0x8000 | 20);
}

TEST(BoardCalibration, OffsetsAndTheEnergyGainReachTheirRegisters) {
  Access access;
  configure(access);
  C::BoardCalibration cal;
  cal.phase[2].voltage_offset = -12;
  cal.phase[2].current_offset = 3;
  cal.phase[2].active_power_offset = -40;
  cal.phase[2].reactive_power_offset = 9;
  cal.phase[2].energy_gain = -120;

  ASSERT_TRUE(access.component.apply_board_calibration(cal));

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UOFFSETC), static_cast<uint16_t>(-12));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IOFFSETC), 3);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_POFFSETC), static_cast<uint16_t>(-40));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_QOFFSETC), 9);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PQGAINC), static_cast<uint16_t>(-120));
}

TEST(BoardCalibration, WhatTheRecordLeavesOutKeepsTheYamlValues) {
  Access access;
  access.component.set_phase_compensation(1, 0.2f);
  configure(access);
  C::BoardCalibration cal;
  cal.phase[0].energy_gain = 5;

  ASSERT_TRUE(access.component.apply_board_calibration(cal));

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UGAINB), 39470);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINB), 48995);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IGAINA), 48995);
  EXPECT_EQ(pga(access, 1), 2);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIB), C::phase_compensation_register(0.2f, 50));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHIA), C::phase_compensation_register(0.1f, 50));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PQGAINA), 5);
}

TEST(BoardCalibration, WhatTheChipCannotRunIsRefusedBeforeTheFirstWrite) {
  struct Case {
    const char *what;
    void (*prepare)(Access &, C::BoardCalibration &);
  };
  const Case cases[] = {
      {"a failed chip", [](Access &a, C::BoardCalibration &) { a.component.mark_failed(); }},
      {"gains owned by enable_gain_calibration",
       [](Access &a, C::BoardCalibration &) { a.component.set_enable_gain_calibration(true); }},
      {"offsets owned by enable_offset_calibration",
       [](Access &a, C::BoardCalibration &cal) {
         a.component.set_enable_offset_calibration(true);
         cal.phase[0].voltage_offset = 1;
       }},
      {"a phase on another current input",
       [](Access &a, C::BoardCalibration &) { a.component.set_current_input(2, 1); }},
      {"a phase on another voltage input",
       [](Access &a, C::BoardCalibration &) { a.component.set_voltage_input(0, 5); }},
      {"no PGA for the transformer's turns",
       [](Access &, C::BoardCalibration &cal) { cal.phase[0].current_gain = 65000; }},
      {"a PGA code past 4X", [](Access &, C::BoardCalibration &cal) { cal.phase[1].pga = 3; }},
      {"a phase past 255 cycles with the shift",
       [](Access &, C::BoardCalibration &cal) { cal.phase[0].phase_cycles = 255; }},
      {"no current scale", [](Access &, C::BoardCalibration &cal) { cal.current_scale = 0; }},
      {"no room for the current peak",
       [](Access &a, C::BoardCalibration &cal) {
         // 3000 reads a 1000:1 transformer: A's 3000 turns then take 4500 at 4X, room for 12.7 A.
         a.component.set_threshold_current_peak_a(60.0f);
         for (auto &phase : cal.phase)
           phase.current_gain = 3000;
       }},
      {"no room for the voltage sag",
       [](Access &a, C::BoardCalibration &cal) {
         // At 7000 the register holds 198 V at most.
         a.component.set_threshold_voltage_sag_v(210.0f);
         cal.phase[1].voltage_gain = 7000;
       }},
      {"no room for the phase loss",
       [](Access &a, C::BoardCalibration &cal) {
         // Held at the lowest voltage gain, as the sag: at 7000 the register holds 198 V at most.
         a.component.set_threshold_phase_loss_v(210.0f);
         cal.phase[1].voltage_gain = 7000;
       }},
      {"no room for the voltage peak",
       [](Access &a, C::BoardCalibration &cal) {
         a.component.set_threshold_voltage_peak_v(1000.0f);
         for (auto &phase : cal.phase)
           phase.voltage_gain = 30000;  // 849 V at most
       }},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.what);
    Access access;
    configure(access);
    C::BoardCalibration cal = station();
    c.prepare(access, cal);
    access.chip.clear_writes();

    bool written = true;
    EXPECT_FALSE(access.component.apply_board_calibration(cal, &written));
    EXPECT_FALSE(written);
    EXPECT_TRUE(access.chip.writes().empty());
    // Nor did it move what the component holds: the board phase, the transformer's reference and
    // the gains it scales the peaks and thresholds by.
    EXPECT_FLOAT_EQ(access.component.get_board_phase(0), 0.0f);
    EXPECT_EQ(access.ct_reference_gain(0), 48995);
    EXPECT_EQ(access.ct_reference_turns(0), 3000.0f);
    for (uint8_t p = 0; p < 3; p++) {
      EXPECT_EQ(access.voltage_gain(p), 39470);
      EXPECT_EQ(access.current_gain(p), 48995);
    }
  }
}

TEST(BoardCalibration, ARegisterThatDoesNotTakeTheWriteIsReported) {
  Access access;
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_IOFFSETA);
  C::BoardCalibration cal;
  cal.phase[0].voltage_offset = 1;
  cal.phase[0].current_offset = 2;

  bool written = false;
  EXPECT_FALSE(access.component.apply_board_calibration(cal, &written));
  EXPECT_TRUE(written);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_UOFFSETA), 1);
}

TEST(BoardCalibration, AGainThatDoesNotTakeLeavesTheCacheOnWhatTheChipRuns) {
  Access access;
  configure(access);
  access.chip.stick(ATM90E32_REGISTER_IGAINB);

  EXPECT_FALSE(access.component.apply_board_calibration(station()));
  access.chip.set(ATM90E32_REGISTER_IPEAKB, 1000);
  EXPECT_NEAR(access.peak_current(1), 1000.0f * 48995.0f / 8192000.0f, 1e-4);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
