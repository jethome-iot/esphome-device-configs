// What reaches the meter: the record's registers after a good read, the YAML's after anything
// else, and what is logged on the way.

#include <new>

#include "common.h"

// Set by a case to have the next nothrow array new fail, as a heap without the block would.
static bool refuse_next_nothrow_array = false;

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
  if (refuse_next_nothrow_array) {
    refuse_next_nothrow_array = false;
    return nullptr;
  }
  return ::operator new[](size);
}

namespace esphome::meter_calibration::testing {
namespace {

using namespace atm90e32;

uint8_t pga_of(const Rig &rig, uint8_t phase) { return (rig.reg(ATM90E32_REGISTER_MMODE1) >> (2 * phase)) & 0x3; }

// The firmware's order, which Rig::boot() follows: the meter configures the chip, the EEPROM and
// its board info come up, and the calibration goes over the meter's YAML values.
TEST(Order, TheMeterTheEepromTheBoardInfoThenTheCalibration) {
  Rig rig({});
  EXPECT_GT(rig.meter.get_setup_priority(), rig.eeprom.get_setup_priority());
  EXPECT_GT(rig.eeprom.get_setup_priority(), rig.board.get_setup_priority());
  EXPECT_GT(rig.board.get_setup_priority(), rig.calibration.get_setup_priority());
}

// The bench's PM380: a blank EEPROM is the board as it ships until the station has run.
TEST(NoRecord, ABlankEepromLeavesTheYamlCalibrationAndLogsOneNote) {
  auto rig = boot_image("no_record_blank");

  EXPECT_EQ(rig->calibration.get_outcome(), Outcome::NO_RECORD);
  EXPECT_FALSE(rig->calibration.is_applied());
  EXPECT_FALSE(rig->board.is_failed());
  EXPECT_FALSE(rig->calibration.is_failed());
  EXPECT_TRUE(log().errors.empty()) << log().errors.front();
  EXPECT_TRUE(log().warnings.empty()) << log().warnings.front();
  EXPECT_TRUE(log().has_info("No factory calibration (the EEPROM carries no board header)"));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IGAINC), YAML_CURRENT_GAIN);
}

TEST(NoRecord, NothingIsReadOrLoggedAfterBoot) {
  auto rig = boot_image("no_record_blank");
  log().clear();
  const size_t reads = rig->chip.reads();

  const size_t transfers = rig->bus.transfers;

  rig->calibration.loop();
  rig->meter.update();

  EXPECT_EQ(rig->bus.transfers, transfers);
  EXPECT_TRUE(log().errors.empty());
  EXPECT_TRUE(log().warnings.empty());
  EXPECT_FALSE(log().has_info("calibration"));
  EXPECT_GT(rig->chip.reads(), reads);  // the meter itself goes on reading
}

TEST(NoRecord, AnEepromWithoutTheFileSaysSo) {
  auto rig = boot_image("no_record_no_file");
  EXPECT_TRUE(log().has_info("No factory calibration (no meter.cal on the EEPROM)"));
  EXPECT_TRUE(log().errors.empty());
  EXPECT_TRUE(log().warnings.empty());
}

TEST(Unusable, ACorruptRecordIsOneErrorAndTheYamlRuns) {
  auto rig = boot_image("corrupt_unknown_key");
  EXPECT_EQ(rig->calibration.get_outcome(), Outcome::CORRUPT);
  EXPECT_TRUE(log().has_error("meter.cal is corrupt (unknown key"));
  EXPECT_EQ(log().errors.size(), 1u);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
}

TEST(Unusable, AnotherBoardsRecordIsAWarningAndTheYamlRuns) {
  auto rig = boot_image("foreign_serial");
  EXPECT_EQ(rig->calibration.get_outcome(), Outcome::FOREIGN);
  EXPECT_TRUE(log().has_warning("meter.cal belongs to another board (it is board PM33-2026-000123's, this is "
                                "PM33-2026-000999)"));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
}

TEST(Unusable, AnEepromThatDoesNotAnswerIsUnreadable) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.bus.present = false;
  rig.boot();
  EXPECT_EQ(rig.calibration.get_outcome(), Outcome::UNREADABLE);
  EXPECT_TRUE(log().has_warning("meter.cal could not be read (the EEPROM does not answer)"));
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
}

// The header read, the part stops answering before the walk reaches the file.
TEST(Unusable, AnEepromThatStopsAnsweringIsUnreadable) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.meter.setup();
  rig.eeprom.setup();
  rig.board.setup();
  rig.bus.present = false;
  rig.calibration.setup();
  EXPECT_EQ(rig.calibration.get_outcome(), Outcome::UNREADABLE);
  EXPECT_TRUE(log().has_warning("meter.cal could not be read (the EEPROM stopped answering)"));
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
}

TEST(Unusable, NoHeapForTheFileIsUnreadable) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.meter.setup();
  rig.eeprom.setup();
  rig.board.setup();
  refuse_next_nothrow_array = true;
  rig.calibration.setup();
  refuse_next_nothrow_array = false;
  EXPECT_EQ(rig.calibration.get_outcome(), Outcome::UNREADABLE);
  EXPECT_TRUE(log().has_warning("meter.cal could not be read (no memory to read it)"));
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
}

// A delay in cycles is a time: a 50 Hz record keeps its cycles on a 60 Hz meter.
TEST(Record, ARecordFromAnotherLineFrequencyKeepsItsCycles) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.meter.set_line_freq(60);
  rig.calibration.set_line_frequency(60);
  rig.boot();
  ASSERT_TRUE(rig.calibration.is_applied());
  EXPECT_TRUE(log().has_info("meter.cal was taken at 50 Hz and the meter runs at 60 Hz"));
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_PHIA), 57);
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_PHIC), 0);
}

TEST(Record, EveryGroupOfFullReachesTheChip) {
  auto rig = boot_image("ok_full");
  ASSERT_EQ(rig->calibration.get_outcome(), Outcome::OK);
  EXPECT_TRUE(rig->calibration.is_applied());
  EXPECT_TRUE(log().errors.empty());
  EXPECT_TRUE(log().warnings.empty());

  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINA), 39470);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINB), 39512);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINC), 39388);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UOFFSETA), static_cast<uint16_t>(-12));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IOFFSETB), static_cast<uint16_t>(-5));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_POFFSETA), static_cast<uint16_t>(-40));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_QOFFSETB), static_cast<uint16_t>(-22));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PQGAINA), static_cast<uint16_t>(-120));
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PQGAINB), 64);
  // PLconst stays the firmware's, which the record's equals.
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PLCONSTH), 0x0861);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PLCONSTL), 0xC468);
}

// igain holds for 1000 turns at the record's PGA; a transformer's gain derives from it.
TEST(Record, ATransformersGainDerivesFromTheRecord) {
  auto rig = boot_image("ok_full");
  // A: 3000 turns, auto. 4X keeps 100 A at 4 x 4.8 ohm x 100 A / 3000 = 0.64 V, under 0.72 V.
  EXPECT_EQ(pga_of(*rig, 0), 2);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IGAINA), 47400);  // 31600 x 3000 / 1000 x 2 / 4
  // B: 3000 turns at 4X: 31655 x 3 x 2 / 4 = 47482.5, rounded away from zero.
  EXPECT_EQ(pga_of(*rig, 1), 2);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IGAINB), 47483);
  // C has no transformer: the record's gain and PGA as they are.
  EXPECT_EQ(pga_of(*rig, 2), 2);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IGAINC), 31540);
}

TEST(Record, ATransformersShiftAddsToTheBoardsPhase) {
  auto rig = boot_image("ok_full");
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PHIA), 57);
  // B: -17 cycles of the board and 0.05 degrees of the transformer, 5.69 cycles at 50 Hz: -11.31.
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PHIB), 0x8000 | 11);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PHIC), 0);
}

// Later changes derive from the record too, as meter_settings makes them.
TEST(Record, ALaterTransformerChangeDerivesFromTheRecord) {
  auto rig = boot_image("ok_full");
  // 2000 turns, auto: 4X would put 0.96 V on the ADC, 2X 0.48 V.
  ASSERT_TRUE(rig->meter.apply_current_transformer(0, 2000, 0.0f, ATM90E32Component::PGA_AUTO));
  EXPECT_EQ(pga_of(*rig, 0), 1);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IGAINA), 63200);  // 31600 x 2000 / 1000 x 2 / 2
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PHIA), 57);
}

TEST(Record, AMinimalRecordChangesNoGain) {
  auto rig = boot_image("ok_minimal");
  EXPECT_EQ(rig->calibration.get_outcome(), Outcome::OK);
  EXPECT_TRUE(rig->calibration.is_applied());
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_IGAINC), YAML_CURRENT_GAIN);
}

TEST(Record, APlconstOtherThanTheFirmwaresIsLoggedAndNotWritten) {
  auto rig = boot_image("ok_full");
  log().clear();
  rig->calibration.record_.plconst = 0x12345678;
  rig->calibration.apply_();
  EXPECT_TRUE(log().has_warning("meter.cal sets PLconst 305419896; the meter's energy scale assumes 140625000"));
  EXPECT_TRUE(rig->calibration.is_applied());
  EXPECT_EQ(rig->reg(ATM90E32_REGISTER_PLCONSTH), 0x0861);
}

TEST(Record, ARecordTheMeterRefusesLeavesTheYamlAndSaysSo) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.meter.set_enable_gain_calibration(true);
  rig.boot();
  EXPECT_EQ(rig.calibration.get_outcome(), Outcome::OK);
  EXPECT_FALSE(rig.calibration.is_applied());
  EXPECT_TRUE(log().has_warning("The meter did not take the factory calibration of board PM33-2026-000123"));
  EXPECT_FALSE(rig.calibration.is_written());
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_UOFFSETA), 0);
}

TEST(Record, ARecordThatDoesNotReadBackIsAnError) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.chip.stick(ATM90E32_REGISTER_UOFFSETA);  // the record writes -12 there
  rig.boot();
  EXPECT_FALSE(rig.calibration.is_applied());
  EXPECT_TRUE(rig.calibration.is_written());
  EXPECT_TRUE(log().has_error("The factory calibration of board PM33-2026-000123 was written but does not read back"));
  EXPECT_FALSE(log().has_warning("the configured calibration runs"));
}

TEST(Record, AMeterThatFailedSetupTakesNothing) {
  Rig rig(vector_file("images/ok_full.bin"));
  rig.meter.setup();
  rig.meter.mark_failed();
  rig.eeprom.setup();
  rig.board.setup();
  rig.calibration.setup();
  EXPECT_EQ(rig.calibration.get_outcome(), Outcome::OK);
  EXPECT_FALSE(rig.calibration.is_applied());
  EXPECT_EQ(rig.reg(ATM90E32_REGISTER_UGAINA), YAML_VOLTAGE_GAIN);
}

// Every outcome dumps; a timestamp past what the calendar shows dumps in seconds.
TEST(Dump, DumpConfigRunsOnEveryOutcome) {
  for (const char *image : {"ok_full", "ok_minimal", "no_record_blank", "corrupt_unknown_key", "foreign_serial"}) {
    SCOPED_TRACE(image);
    auto rig = boot_image(image);
    rig->calibration.dump_config();
  }
  auto rig = boot_image("ok_full");
  rig->calibration.record_.timestamp_unix_s = INT64_MAX;
  rig->calibration.dump_config();
  rig->calibration.record_.timestamp_unix_s = 99999999999999999LL;
  rig->calibration.dump_config();
}

TEST(Record, BoardCalibrationMapsEachGroup) {
  MeterCal cal;
  ASSERT_EQ(parse(vector_text("files/full.json"), &cal), Outcome::OK);
  const auto board = MeterCalibration::board_calibration(cal);
  EXPECT_FLOAT_EQ(board.current_scale, 1000.0f);
  EXPECT_EQ(board.phase[0].pga, 1);
  EXPECT_EQ(board.phase[2].pga, 2);
  EXPECT_EQ(board.phase[1].voltage_gain.value_or(0), 39512);
  EXPECT_EQ(board.phase[1].current_gain.value_or(0), 31655);
  EXPECT_EQ(board.phase[2].voltage_offset.value_or(0), 7);
  EXPECT_EQ(board.phase[2].current_offset.value_or(0), 2);
  EXPECT_EQ(board.phase[1].active_power_offset.value_or(0), 15);
  EXPECT_EQ(board.phase[2].reactive_power_offset.value_or(0), -1);
  EXPECT_EQ(board.phase[0].energy_gain.value_or(0), -120);
  EXPECT_EQ(board.phase[1].phase_cycles.value_or(0), -17);

  ASSERT_EQ(parse(vector_text("files/minimal.json"), &cal), Outcome::OK);
  const auto minimal = MeterCalibration::board_calibration(cal);
  for (const auto &phase : minimal.phase) {
    EXPECT_EQ(phase.pga, 0);
    EXPECT_FALSE(phase.voltage_gain.has_value() || phase.current_gain.has_value() || phase.voltage_offset.has_value() ||
                 phase.active_power_offset.has_value() || phase.energy_gain.has_value() ||
                 phase.phase_cycles.has_value());
  }
}

}  // namespace
}  // namespace esphome::meter_calibration::testing
