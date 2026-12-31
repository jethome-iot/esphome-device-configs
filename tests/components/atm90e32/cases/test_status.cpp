// The EMM status flags, the IRQ0 and WarnOut pins and the thresholds the copy adds (Atmel-46003,
// 5.2.2 and pp. 45-47, 60-66).

#include <gtest/gtest.h>

#include "common.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome::atm90e32::testing {
namespace {

constexpr uint8_t EMMSTATE0 = 0, EMMSTATE1 = 1, CRC = 2, WARNOUT = 3;

void configure(Access &access) {
  for (uint8_t phase = 0; phase < 3; ++phase) {
    access.component.set_volt_gain(phase, 39470);
    access.component.set_ct_gain(phase, 48995);
  }
  access.component.set_line_freq(50);
  access.component.set_current_phases(3);
  access.configure_chip();
}

TEST(Status, EachFlagFollowsItsBit) {
  Access access;
  binary_sensor::BinarySensor over_current_b, sag_c, neutral, crc;
  access.component.add_status_flag(&over_current_b, EMMSTATE0, 1 << 14);
  access.component.add_status_flag(&sag_c, EMMSTATE1, 1 << 12);
  access.component.add_status_flag(&neutral, EMMSTATE0, 1 << 7);
  access.component.add_status_flag(&crc, CRC, 1 << 0);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 14);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE1, 1 << 12);
  access.chip.set(ATM90E32_REGISTER_CRCERRSTATUS, 0);

  access.poll_status();

  EXPECT_TRUE(over_current_b.state);
  EXPECT_TRUE(sag_c.state);
  EXPECT_FALSE(neutral.state);
  EXPECT_FALSE(crc.state);

  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 7);
  access.chip.set(ATM90E32_REGISTER_CRCERRSTATUS, 1);
  access.poll_status();

  EXPECT_FALSE(over_current_b.state);
  EXPECT_TRUE(neutral.state);
  EXPECT_TRUE(crc.state);
}

TEST(Status, AFlagPastTheTableIsDroppedAndTheRestStillWork) {
  Access access;
  static binary_sensor::BinarySensor flags[41];
  for (auto &flag : flags)
    access.component.add_status_flag(&flag, EMMSTATE0, 1 << 7);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 7);

  access.poll_status();

  EXPECT_TRUE(flags[39].state);
  EXPECT_FALSE(flags[40].has_state());
}

TEST(Status, OnlyTheRegistersAFlagNeedsAreRead) {
  Access access;
  binary_sensor::BinarySensor sag;
  access.component.add_status_flag(&sag, EMMSTATE1, 1 << 14);
  const size_t before = access.chip.reads();

  access.poll_status();

  EXPECT_EQ(access.chip.reads(), before + 1);
}

TEST(Status, WithoutItsPinTheWarningIsTheCrcErrorStatus) {
  Access access;
  binary_sensor::BinarySensor warning;
  access.component.add_status_flag(&warning, WARNOUT, 1);
  access.chip.set(ATM90E32_REGISTER_CRCERRSTATUS, 1 << 1);  // internal error

  access.poll_status();

  EXPECT_TRUE(warning.state);
}

TEST(Status, WithItsPinTheWarningIsThePin) {
  Access access;
  FakePin warnout;
  binary_sensor::BinarySensor warning;
  access.component.set_warnout_pin(&warnout);
  access.component.add_status_flag(&warning, WARNOUT, 1);
  access.chip.set(ATM90E32_REGISTER_CRCERRSTATUS, 0x3);
  warnout.level = false;
  const size_t before = access.chip.reads();

  access.poll_status();

  EXPECT_FALSE(warning.state);
  EXPECT_EQ(access.chip.reads(), before);
}

TEST(Status, Irq0EnablesTheConfiguredFlagsAndMergesIrq1) {
  Access access;
  FakePin irq0;
  binary_sensor::BinarySensor over_voltage_a, loss_b, warning;
  access.component.set_irq0_pin(&irq0);
  access.component.add_status_flag(&over_voltage_a, EMMSTATE0, 1 << 12);
  access.component.add_status_flag(&loss_b, EMMSTATE1, 1 << 9);
  access.component.add_status_flag(&warning, WARNOUT, 1);

  configure(access);

  EXPECT_TRUE(irq0.was_set_up);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTEN0), 1 << 12);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTEN1), 1 << 9);
  // WarnOut stays off IRQ0: a lasting CRC error would hold it.
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IRQ0MERGECFG), 0x0001);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

TEST(Status, AWarnOutPinIsSetUp) {
  Access access;
  FakePin warnout;
  access.component.set_warnout_pin(&warnout);

  configure(access);

  EXPECT_TRUE(warnout.was_set_up);
}

TEST(Status, AWarnOutChangeReadsTheFlagsAtOnce) {
  Access access;
  FakePin warnout;
  binary_sensor::BinarySensor warning, crc;
  access.component.set_warnout_pin(&warnout);
  access.component.add_status_flag(&warning, WARNOUT, 1);
  access.component.add_status_flag(&crc, CRC, 1 << 0);
  access.chip.set(ATM90E32_REGISTER_CRCERRSTATUS, 1);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);

  warnout.level = true;
  delay(101);
  access.loop_pins();

  EXPECT_TRUE(warning.state);
  EXPECT_TRUE(crc.state);

  // A level that stays reads nothing more.
  const size_t before = access.chip.reads();
  access.loop_pins();
  EXPECT_EQ(access.chip.reads(), before);
}

TEST(Status, AnAssertedIrq0ClearsTheLatchedEventsAndPublishes) {
  Access access;
  FakePin irq0;
  binary_sensor::BinarySensor over_current_a;
  access.component.set_irq0_pin(&irq0);
  access.component.add_status_flag(&over_current_a, EMMSTATE0, 1 << 15);
  configure(access);
  access.chip.set(ATM90E32_REGISTER_EMMINTSTATE0, 1 << 15);
  access.chip.set(ATM90E32_REGISTER_EMMINTSTATE1, 1 << 8);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 15);
  irq0.level = true;

  delay(101);
  access.loop_pins();

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTSTATE0), 0);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTSTATE1), 0);
  EXPECT_TRUE(over_current_a.state);
}

TEST(Status, Irq0IsServedAtMostEvery100ms) {
  Access access;
  FakePin irq0;
  binary_sensor::BinarySensor over_current_a;
  access.component.set_irq0_pin(&irq0);
  access.component.add_status_flag(&over_current_a, EMMSTATE0, 1 << 15);
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  irq0.level = true;
  delay(101);
  access.loop_pins();
  const size_t after_first = access.chip.reads();

  access.loop_pins();
  EXPECT_EQ(access.chip.reads(), after_first);

  delay(101);
  access.loop_pins();
  EXPECT_GT(access.chip.reads(), after_first);
}

TEST(Status, ASilentChipGetsNoFlagsFromTheIrqPin) {
  Access access;
  FakePin irq0;
  binary_sensor::BinarySensor over_current_a;
  access.component.set_irq0_pin(&irq0);
  access.component.add_status_flag(&over_current_a, EMMSTATE0, 1 << 15);
  // The chip went silent after the last update: no warning status yet, MeterEn reads 0.
  access.chip.set(ATM90E32_REGISTER_METEREN, 0);
  access.chip.set(ATM90E32_REGISTER_EMMSTATE0, 1 << 15);
  access.chip.set(ATM90E32_REGISTER_EMMINTSTATE0, 1 << 15);
  ASSERT_FALSE(access.component.status_has_warning());
  irq0.level = true;
  delay(101);

  access.loop_pins();

  EXPECT_FALSE(over_current_a.has_state());
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTSTATE0), 1 << 15);

  // It answers again: the next service, 100 ms on, reads and clears.
  access.chip.set(ATM90E32_REGISTER_METEREN, 1);
  delay(101);
  access.loop_pins();
  EXPECT_TRUE(over_current_a.state);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTSTATE0), 0);
}

TEST(Status, AQuietIrq0ReadsNothing) {
  Access access;
  FakePin irq0;
  access.component.set_irq0_pin(&irq0);
  irq0.level = false;
  const size_t before = access.chip.reads();

  access.loop_pins();

  EXPECT_EQ(access.chip.reads(), before);
}

TEST(Status, WithoutIrq0NoInterruptIsEnabled) {
  Access access;
  binary_sensor::BinarySensor over_current_a;
  access.component.add_status_flag(&over_current_a, EMMSTATE0, 1 << 15);

  configure(access);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_EMMINTEN0), 0);
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_IRQ0MERGECFG), 0);
}

TEST(Status, DumpConfigLogsWhatTheCopyAdds) {
  Access access;
  FakePin irq0, warnout;
  sensor::Sensor neutral, angle;
  binary_sensor::BinarySensor loss;
  access.component.set_irq0_pin(&irq0);
  access.component.set_warnout_pin(&warnout);
  access.component.set_neutral_current_sensor(&neutral);
  access.component.set_voltage_phase_angle_sensor(1, &angle);
  access.component.add_status_flag(&loss, EMMSTATE1, 1 << 10);
  access.component.set_threshold_phase_loss_v(100.0f);
  access.component.set_threshold_neutral_current_a(12.5f);

  access.component.dump_config();  // runs under the sanitizers: every new pointer may be null
}

TEST(Thresholds, PhaseLossIsScaledAsTheSagThresholdIs) {
  Access access;
  access.component.set_threshold_phase_loss_v(100.0f);
  access.component.set_threshold_neutral_current_a(12.5f);

  configure(access);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHASELOSSTH),
            ATM90E32Component::calculate_voltage_threshold_from_volts(100.0f, 39470));
  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_INWARNTH), 12500);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

TEST(Thresholds, PhaseLossFollowsAVoltageGainWrittenAtRunTime) {
  Access access;
  access.component.set_threshold_phase_loss_v(100.0f);
  configure(access);

  for (uint8_t phase = 0; phase < 3; ++phase)
    access.write_gains(phase, 30000, 48995);

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_PHASELOSSTH),
            ATM90E32Component::calculate_voltage_threshold_from_volts(100.0f, 30000));
  EXPECT_EQ(access.chip.reg(FakeATM90E32::CFGREGACCEN), 0);
  EXPECT_EQ(access.chip.locked_writes(), 0u);
}

TEST(Thresholds, UnsetThresholdsKeepThePowerOnValues) {
  Access access;
  access.chip.set(ATM90E32_REGISTER_PHASELOSSTH, 0x0400);
  access.chip.set(ATM90E32_REGISTER_INWARNTH, 0xFFFF);

  configure(access);

  // The soft reset in setup restores the chip's own defaults; the model has none for these, so
  // the case only checks the copy writes neither.
  for (const auto &w : access.chip.writes()) {
    EXPECT_NE(w.address, ATM90E32_REGISTER_PHASELOSSTH);
    EXPECT_NE(w.address, ATM90E32_REGISTER_INWARNTH);
  }
}

}  // namespace
}  // namespace esphome::atm90e32::testing
