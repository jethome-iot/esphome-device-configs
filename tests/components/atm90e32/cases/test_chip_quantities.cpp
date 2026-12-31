// The whole-meter quantities the copy adds: the calculated neutral current and the chip's
// all-phase sums (Atmel-46003, Table-13 and -14).

#include <gtest/gtest.h>

#include "common.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::atm90e32::testing {
namespace {

void set32(FakeATM90E32 &chip, uint16_t high, uint16_t low, int32_t value) {
  chip.set(high, static_cast<uint16_t>(static_cast<uint32_t>(value) >> 16));
  chip.set(low, static_cast<uint16_t>(value));
}

TEST(ChipQuantities, TheNeutralCurrentIsReadAtDCHInMilliamps) {
  Access access;
  sensor::Sensor neutral;
  access.component.set_neutral_current_sensor(&neutral);
  access.chip.set(0xDC, 12345);
  access.chip.set(0xD8, 999);

  access.update_chip();

  EXPECT_FLOAT_EQ(neutral.get_state(), 12.345f);
}

TEST(ChipQuantities, TheTotalsAreSigned32BitPairsAtThePhaseScale) {
  Access access;
  sensor::Sensor p, q, s, fundamental, harmonic;
  access.component.set_total_active_power_sensor(&p);
  access.component.set_total_reactive_power_sensor(&q);
  access.component.set_total_apparent_power_sensor(&s);
  access.component.set_total_fundamental_power_sensor(&fundamental);
  access.component.set_total_harmonic_power_sensor(&harmonic);
  set32(access.chip, ATM90E32_REGISTER_PMEANT, ATM90E32_REGISTER_PMEANTLSB, 9375000);    // 3000 W
  set32(access.chip, ATM90E32_REGISTER_QMEANT, ATM90E32_REGISTER_QMEANTLSB, -1562500);   // -500 var
  set32(access.chip, ATM90E32_REGISTER_SMEANT, ATM90E32_REGISTER_SAMEANTLSB, 9500000);   // 3040 VA
  set32(access.chip, ATM90E32_REGISTER_PMEANTF, ATM90E32_REGISTER_PMEANTFLSB, 9000000);  // 2880 W
  set32(access.chip, ATM90E32_REGISTER_PMEANTH, ATM90E32_REGISTER_PMEANTHLSB, 375000);   // 120 W

  access.update_chip();

  EXPECT_NEAR(p.get_state(), 3000.0f, 0.01f);
  EXPECT_NEAR(q.get_state(), -500.0f, 0.01f);
  EXPECT_NEAR(s.get_state(), 3040.0f, 0.01f);
  EXPECT_NEAR(fundamental.get_state(), 2880.0f, 0.01f);
  EXPECT_NEAR(harmonic.get_state(), 120.0f, 0.01f);
}

TEST(ChipQuantities, TheTotalPowerFactorIsSignedInThousandths) {
  Access access;
  sensor::Sensor pf;
  access.component.set_total_power_factor_sensor(&pf);
  access.chip.set(ATM90E32_REGISTER_PFMEANT, static_cast<uint16_t>(-987));

  access.update_chip();

  EXPECT_FLOAT_EQ(pf.get_state(), -0.987f);
}

TEST(ChipQuantities, TheTotalEnergiesAccumulateTheirClearOnReadRegisters) {
  Access access;
  sensor::Sensor fa, ra, fq, rq, s;
  access.component.set_total_forward_active_energy_sensor(&fa);
  access.component.set_total_reverse_active_energy_sensor(&ra);
  access.component.set_total_forward_reactive_energy_sensor(&fq);
  access.component.set_total_reverse_reactive_energy_sensor(&rq);
  access.component.set_total_apparent_energy_sensor(&s);
  access.chip.set(ATM90E32_REGISTER_APENERGYT, 3200);  // 10 Wh
  access.chip.set(ATM90E32_REGISTER_ANENERGYT, 320);
  access.chip.set(ATM90E32_REGISTER_RPENERGYT, 32);
  access.chip.set(ATM90E32_REGISTER_RNENERGYT, 64);
  access.chip.set(ATM90E32_REGISTER_SAENERGYT, 6400);

  access.update_chip();
  access.chip.set(ATM90E32_REGISTER_APENERGYT, 3200);
  access.update_chip();

  EXPECT_FLOAT_EQ(fa.get_state(), 20.0f);
  EXPECT_FLOAT_EQ(ra.get_state(), 1.0f);
  EXPECT_FLOAT_EQ(fq.get_state(), 0.1f);
  EXPECT_FLOAT_EQ(rq.get_state(), 0.2f);
  EXPECT_FLOAT_EQ(s.get_state(), 20.0f);
}

TEST(ChipQuantities, TotalFundamentalAndHarmonicEnergiesReadTheTotalRegisters) {
  Access access;
  sensor::Sensor ff, rf, fh, rh;
  access.component.set_total_forward_fundamental_energy_sensor(&ff);
  access.component.set_total_reverse_fundamental_energy_sensor(&rf);
  access.component.set_total_forward_harmonic_energy_sensor(&fh);
  access.component.set_total_reverse_harmonic_energy_sensor(&rh);
  access.chip.set(ATM90E32_REGISTER_APENERGYTF, 3200);
  access.chip.set(ATM90E32_REGISTER_ANENERGYTF, 320);
  access.chip.set(ATM90E32_REGISTER_APENERGYTH, 32);
  access.chip.set(ATM90E32_REGISTER_ANENERGYTH, 64);

  access.update_chip();

  EXPECT_FLOAT_EQ(ff.get_state(), 10.0f);
  EXPECT_FLOAT_EQ(rf.get_state(), 1.0f);
  EXPECT_FLOAT_EQ(fh.get_state(), 0.1f);
  EXPECT_FLOAT_EQ(rh.get_state(), 0.2f);
}

TEST(ChipQuantities, DrainingBetweenUpdatesKeepsEnergyTheRegisterCouldNotHold) {
  Access access;
  sensor::Sensor total;
  access.component.set_total_forward_active_energy_sensor(&total);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);

  // 60000 counts are 187.5 Wh, about ten seconds at 69 kW: two of them are more than the 16-bit
  // register holds.
  access.chip.set(ATM90E32_REGISTER_APENERGYT, 60000);
  access.drain_energy();
  access.chip.set(ATM90E32_REGISTER_APENERGYT, 60000);
  access.drain_energy();
  access.update_chip();

  EXPECT_FLOAT_EQ(total.get_state(), 120000.0f * 10.0f / 3200.0f);
}

TEST(ChipQuantities, SetupStartsTheOneSecondDrainOnlyForConfiguredEnergies) {
  // The scheduler keeps the interval, and with it a pointer to the component, after the case ends;
  // so the component and its sensor live as long as the process.
  static auto &access = *new Access;
  static auto &reactive_b = *new sensor::Sensor;
  access.component.set_forward_reactive_energy_sensor(1, &reactive_b);
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.configure_chip();
  access.chip.set(ATM90E32_REGISTER_RPENERGYA + 1, 500);
  access.chip.set(ATM90E32_REGISTER_RPENERGYA, 700);  // phase A has no sensor: left alone

  delay(1001);
  App.scheduler.call(millis());

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_RPENERGYA + 1), 0);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_RPENERGYA), 700);
}

// Every energy the copy adds, each with its own count: a drain row that fed another energy's total
// would show up as a wrong value on one of these sensors.
TEST(ChipQuantities, EachDrainedRegisterFeedsItsOwnEnergy) {
  Access access;
  struct Row {
    uint16_t a_register;
    sensor::Sensor sensor;
  };
  static Row phase_rows[3][7];
  static Row chip_rows[9];
  using C = ATM90E32Component;
  void (C::*phase_setters[7])(int, sensor::Sensor *) = {
      &C::set_forward_reactive_energy_sensor,
      &C::set_reverse_reactive_energy_sensor,
      &C::set_apparent_energy_sensor,
      &C::set_forward_fundamental_energy_sensor,
      &C::set_reverse_fundamental_energy_sensor,
      &C::set_forward_harmonic_energy_sensor,
      &C::set_reverse_harmonic_energy_sensor,
  };
  const uint16_t phase_bases[7] = {ATM90E32_REGISTER_RPENERGYA,  ATM90E32_REGISTER_RNENERGYA,
                                   ATM90E32_REGISTER_SENERGYA,   ATM90E32_REGISTER_APENERGYAF,
                                   ATM90E32_REGISTER_ANENERGYAF, ATM90E32_REGISTER_APENERGYAH,
                                   ATM90E32_REGISTER_ANENERGYAH};
  void (C::*chip_setters[9])(sensor::Sensor *) = {
      &C::set_total_forward_active_energy_sensor,
      &C::set_total_reverse_active_energy_sensor,
      &C::set_total_forward_reactive_energy_sensor,
      &C::set_total_reverse_reactive_energy_sensor,
      &C::set_total_apparent_energy_sensor,
      &C::set_total_forward_fundamental_energy_sensor,
      &C::set_total_reverse_fundamental_energy_sensor,
      &C::set_total_forward_harmonic_energy_sensor,
      &C::set_total_reverse_harmonic_energy_sensor,
  };
  const uint16_t chip_registers[9] = {
      ATM90E32_REGISTER_APENERGYT,  ATM90E32_REGISTER_ANENERGYT,  ATM90E32_REGISTER_RPENERGYT,
      ATM90E32_REGISTER_RNENERGYT,  ATM90E32_REGISTER_SAENERGYT,  ATM90E32_REGISTER_APENERGYTF,
      ATM90E32_REGISTER_ANENERGYTF, ATM90E32_REGISTER_APENERGYTH, ATM90E32_REGISTER_ANENERGYTH};
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  uint16_t count = 100;
  for (uint8_t phase = 0; phase < 3; ++phase) {
    for (int i = 0; i < 7; ++i) {
      auto &row = phase_rows[phase][i];
      row.a_register = phase_bases[i] + phase;
      (access.component.*phase_setters[i])(phase, &row.sensor);
      access.chip.set(row.a_register, count++);
    }
  }
  for (int i = 0; i < 9; ++i) {
    chip_rows[i].a_register = chip_registers[i];
    (access.component.*chip_setters[i])(&chip_rows[i].sensor);
    access.chip.set(chip_registers[i], count++);
  }

  access.drain_energy();
  // Clear on read: each register the drain took is empty again, so the next read adds nothing twice.
  for (auto &phase : phase_rows) {
    for (auto &row : phase)
      EXPECT_EQ(access.chip.reg(row.a_register), 0) << row.a_register;
  }
  for (auto &row : chip_rows)
    EXPECT_EQ(access.chip.reg(row.a_register), 0) << row.a_register;
  for (uint8_t phase = 0; phase < 3; ++phase)
    access.update_phase(phase);
  access.update_chip();

  count = 100;
  for (auto &phase : phase_rows) {
    for (auto &row : phase) {
      SCOPED_TRACE(row.a_register);
      EXPECT_FLOAT_EQ(row.sensor.get_state(), count++ * 10.0f / 3200.0f);
    }
  }
  for (auto &row : chip_rows) {
    SCOPED_TRACE(row.a_register);
    EXPECT_FLOAT_EQ(row.sensor.get_state(), count++ * 10.0f / 3200.0f);
  }
}

TEST(ChipQuantities, AnEnergyTotalCarriesPast32BitsWithoutLosingADrain) {
  Access access;
  sensor::Sensor total;
  access.component.set_total_forward_active_energy_sensor(&total);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  // 2^32 counts are 13.4 MWh: eight days at 69 kW.
  access.total_forward_active_count() = 0xFFFFFFFFull - 10;

  access.chip.set(ATM90E32_REGISTER_APENERGYT, 60000);
  access.drain_energy();  // crosses 2^32 between two publications
  access.chip.set(ATM90E32_REGISTER_APENERGYT, 100);
  access.update_chip();

  EXPECT_EQ(access.total_forward_active_count(), 0xFFFFFFFFull - 10 + 60100);
  EXPECT_FLOAT_EQ(total.get_state(),
                  static_cast<float>(static_cast<double>(0xFFFFFFFFull - 10 + 60100) * 10.0 / 3200.0));
}

TEST(ChipQuantities, AChipTotalEnergyAloneStartsTheDrain) {
  static auto &access = *new Access;  // the interval outlives the case, as above
  static auto &total = *new sensor::Sensor;
  access.component.set_total_reverse_active_energy_sensor(&total);
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.configure_chip();
  access.chip.set(ATM90E32_REGISTER_ANENERGYT, 900);

  delay(1001);
  App.scheduler.call(millis());

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_ANENERGYT), 0);
}

TEST(ChipQuantities, NoEnergySensorStartsNoDrain) {
  static auto &access = *new Access;
  static auto &neutral = *new sensor::Sensor;
  access.component.set_neutral_current_sensor(&neutral);
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.configure_chip();
  const size_t before = access.chip.reads();

  delay(1001);
  App.scheduler.call(millis());

  EXPECT_EQ(access.chip.reads(), before);
}

TEST(ChipQuantities, NoDrainWhileTheChipIsSilent) {
  Access access;
  sensor::Sensor total;
  access.component.set_total_apparent_energy_sensor(&total);
  access.chip.set(ATM90E32_REGISTER_METEREN, 0);
  access.chip.set(ATM90E32_REGISTER_SAENERGYT, 400);

  access.drain_energy();

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_SAENERGYT), 400);
}

TEST(ChipQuantities, DrainingResumesAsSoonAsTheChipAnswersAgain) {
  Access access;
  sensor::Sensor total;
  access.component.set_total_apparent_energy_sensor(&total);
  access.chip.set(ATM90E32_REGISTER_METEREN, 0);
  access.component.update();  // the warning status stays until the next update
  ASSERT_TRUE(access.component.status_has_warning());
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  access.chip.set(ATM90E32_REGISTER_SAENERGYT, 400);

  access.drain_energy();

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_SAENERGYT), 0);
}

TEST(ChipQuantities, NothingIsReadForSensorsThatAreNotConfigured) {
  Access access;
  const size_t before = access.chip.reads();

  access.update_chip();

  EXPECT_EQ(access.chip.reads(), before);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
