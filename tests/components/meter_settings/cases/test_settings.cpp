// meter.json, the chip it is written to, and the entities that show and change it.

#include <ArduinoJson.h>
#include <cmath>
#include <gtest/gtest.h>

#include "common.h"

namespace esphome::meter_settings::testing {
namespace {

using C = ATM90E32Component;
using Result = MeterSettings::Result;
constexpr Result OK = Result::OK;
constexpr Result REFUSED = Result::REFUSED;
constexpr Result FAILED = Result::FAILED;
constexpr Result UNAVAILABLE = Result::UNAVAILABLE;

JsonDocument parse(const std::string &text) {
  JsonDocument doc;
  EXPECT_EQ(deserializeJson(doc, text), DeserializationError::Ok) << text;
  return doc;
}

PhaseRecord turns(float value) {
  PhaseRecord record;
  record.turns = value;
  return record;
}

// --- Boot ---

TEST_F(Settings, WithoutAFileThePhasesRunTheirYamlValues) {
  this->rig->boot();

  EXPECT_TRUE(this->rig->settings.has_phase(0));
  EXPECT_TRUE(this->rig->settings.has_phase(1));
  EXPECT_FALSE(this->rig->settings.has_phase(2));
  EXPECT_FALSE(this->rig->settings.stored(0));
  const auto a = this->rig->settings.setting(0);
  EXPECT_EQ(a.turns, 3000);
  EXPECT_EQ(a.pga, PGA_AUTO);
  const auto b = this->rig->settings.setting(1);
  EXPECT_FLOAT_EQ(b.phase_shift, 0.05f);
  EXPECT_EQ(b.pga, 2);
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->phi(1), C::phase_compensation_register(0.05f, 50));
  // The entities show what is in force.
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  EXPECT_EQ(this->rig->shift_a.state, 0);
  EXPECT_EQ(std::string(this->rig->pga_a.current_option().c_str()), "auto");
  EXPECT_EQ(this->rig->turns_b.state, 3000);
  EXPECT_FALSE(file_exists());
}

// meter_calibration writes the board's phase before the settings set up: the shift's range follows
// it, as PhiX holds the two together.
TEST_F(Settings, TheShiftsRangeFollowsTheBoardPhaseInForce) {
  this->rig->meter.setup();
  ATM90E32Component::JetHomeCalibrationUpdate board;
  board.phase_degrees = 0.5f;
  ASSERT_TRUE(this->rig->meter.apply_phase_calibration(0, board));
  this->rig->storage.setup();
  this->rig->keeper.setup();
  this->rig->settings.setup();

  EXPECT_FLOAT_EQ(this->rig->shift_a.traits.get_min_value(), -2.741f);
  EXPECT_FLOAT_EQ(this->rig->shift_a.traits.get_max_value(), 1.741f);
}

// The firmware's order: the keeper's folder, then meter_calibration at DATA - 2, which the
// transformers' gains derive from, then the settings.
TEST_F(Settings, TheSettingsSetUpAfterTheKeeperAndTheFactoryCalibration) {
  EXPECT_LT(this->rig->settings.get_setup_priority(), this->rig->keeper.get_setup_priority());
  EXPECT_LT(this->rig->settings.get_setup_priority(), setup_priority::DATA - 2.0f);
  EXPECT_LT(this->rig->keeper.get_setup_priority(), this->rig->meter.get_setup_priority());
}

TEST_F(Settings, ARecordIsWrittenToTheChipOverTheYamlValues) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000,"phase_shift":-0.1},)"
             R"({"phase":"b","pga":"4X","turns":1500.5}]})");
  this->rig->boot();

  const auto a = this->rig->settings.setting(0);
  EXPECT_EQ(a.turns, 2000);
  EXPECT_FLOAT_EQ(a.phase_shift, -0.1f);
  EXPECT_EQ(a.pga, PGA_AUTO);  // not in the record: the YAML's
  EXPECT_TRUE(this->rig->settings.stored(0));
  EXPECT_EQ(this->gain(0), 65327);  // 2000 turns: 2X
  EXPECT_EQ(this->pga(0), 1);
  EXPECT_EQ(this->phi(0), C::phase_compensation_register(-0.1f, 50));
  EXPECT_EQ(this->gain(1), 24506);  // 48995 x 1500.5 / 3000 at 4X
  EXPECT_EQ(this->phi(1), C::phase_compensation_register(0.05f, 50));
  EXPECT_EQ(this->rig->turns_a.state, 2000);
  EXPECT_FLOAT_EQ(this->rig->shift_a.state, -0.1f);
  EXPECT_FLOAT_EQ(this->rig->turns_b.state, 1500.5f);
}

TEST_F(Settings, ARecordThatBreaksARuleIsDroppedAndTheRestLoad) {
  write_file(R"({"version":1,"records":[)"
             R"({"phase":"A","turns":0},)"
             R"({"phase":"A","turns":100001},)"
             R"({"phase":"A","turns":"many"},)"
             R"({"phase":"A","phase_shift":"x"},)"
             R"({"phase":"A","pga":"8x"},)"
             R"({"phase":"A","turns":null},)"
             R"({"phase":"A"},)"
             R"({"phase":"D","turns":2000},)"
             R"({"turns":2000},)"
             R"({"phase":"B","turns":1500}]})");
  this->rig->boot();

  EXPECT_FALSE(this->rig->settings.stored(0));
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_TRUE(this->rig->settings.stored(1));
  EXPECT_EQ(this->gain(1), 24498);
  EXPECT_TRUE(log().has_warning("turns must be above 0"));
  EXPECT_TRUE(log().has_warning("pga must be auto, 1x, 2x or 4x"));
  EXPECT_TRUE(log().has_warning("phase_shift must be a number"));
  EXPECT_TRUE(log().has_warning("the record sets nothing"));
  EXPECT_TRUE(log().has_warning("without a phase"));
}

TEST_F(Settings, OfTwoRecordsForAPhaseTheLaterWins) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000},{"phase":"A","turns":1000}]})");
  this->rig->boot();

  EXPECT_EQ(this->rig->settings.setting(0).turns, 1000);
  EXPECT_TRUE(log().has_warning("listed twice"));
}

// What the firmware skipped would be gone after one write: the file runs what it read and is kept.
TEST_F(Settings, AFileThatDidNotLoadWholeRunsItsRecordsAndIsNotWrittenOver) {
  const char *const files[] = {
      R"({"version":1,"records":[{"phase":"A","turns":0},{"phase":"B","turns":1500}]})",
      R"({"version":1,"records":[{"phase":"B","turns":1500,"polarity":"reversed"}]})",
      R"({"version":1,"records":[{"phase":"B","turns":1500}],"note":"kept"})",
      R"({"version":2,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":"2","records":[{"phase":"B","turns":1500}]})",
      R"({"version":0,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":null,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":1.0,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":-1,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":4294967297,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":true,"records":[{"phase":"B","turns":1500}]})",
      R"({"version":1,"records":[{"phase":"B","turns":2000},{"phase":"B","turns":1500}]})",
  };
  for (const char *text : files) {
    SCOPED_TRACE(text);
    write_file(text);
    log().clear();
    this->rig = new Rig();
    rigs().push_back(this->rig);
    this->rig->boot();

    EXPECT_FALSE(this->rig->settings.file_loaded());
    EXPECT_EQ(this->rig->settings.setting(1).turns, 1500);
    EXPECT_EQ(this->gain(1), 24498);
    EXPECT_TRUE(log().has_error("meter.json holds what this firmware does not read"));
    std::string error;
    EXPECT_EQ(this->rig->settings.change(1, turns(2000), &error), UNAVAILABLE);
    EXPECT_EQ(error, "meter.json did not load whole; fix it and reboot");
    EXPECT_EQ(this->rig->settings.reset(1, &error), UNAVAILABLE);
    EXPECT_EQ(read_file(), text);
  }
}

TEST_F(Settings, AWholeFileIsWrittenOver) {
  // Version 1, or none, which the loader takes as 1.
  for (const char *text :
       {R"({"version":1,"records":[{"phase":"B","turns":1500}]})", R"({"records":[{"phase":"B","turns":1500}]})"}) {
    SCOPED_TRACE(text);
    write_file(text);
    log().clear();
    this->rig = new Rig();
    rigs().push_back(this->rig);
    this->rig->boot();
    EXPECT_TRUE(this->rig->settings.file_loaded());
    EXPECT_FALSE(log().has_error("meter.json"));
    std::string error;
    EXPECT_EQ(this->rig->settings.change(1, turns(2000), &error), OK) << error;
    EXPECT_NE(read_file().find("2000"), std::string::npos);
  }
}

TEST_F(Settings, AFileThatDoesNotParseLeavesTheYamlValuesAndTheFile) {
  write_file("{oops");
  this->rig->boot();

  EXPECT_FALSE(this->rig->settings.stored(0));
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_EQ(read_file(), "{oops");
}

TEST_F(Settings, AFileThatDidNotLoadRefusesEveryChangeUntilFixed) {
  write_file("{oops");
  this->rig->boot();
  ASSERT_FALSE(this->rig->settings.file_loaded());
  this->rig->chip.clear_writes();

  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(2000), &error), UNAVAILABLE);
  EXPECT_EQ(error, "meter.json did not load whole; fix it and reboot");
  EXPECT_EQ(this->rig->settings.reset(0, &error), UNAVAILABLE);
  // An entity is refused the same way, and shows the value in force.
  this->rig->turns_a.make_call().set_value(2000).perform();
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_EQ(read_file(), "{oops");
}

TEST_F(Settings, AMissingFileIsNoFailure) {
  this->rig->boot();
  EXPECT_TRUE(this->rig->settings.file_loaded());
  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(2000), &error), OK) << error;
  EXPECT_TRUE(file_exists());
}

TEST_F(Settings, TheKeeperNeitherHoldsNorResetsMeterJson) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->boot();
  const std::string before = read_file();

  EXPECT_TRUE(this->rig->keeper.settings().empty());
  EXPECT_EQ(this->rig->keeper.get_settings("meter"), nullptr);
  this->rig->keeper.reset_all();
  EXPECT_EQ(read_file(), before);
  EXPECT_TRUE(this->rig->settings.stored(0));
  EXPECT_EQ(this->gain(0), 65327);
}

TEST_F(Settings, ARecordThePhaseCannotTakeIsKeptAndTheYamlValuesRun) {
  // 6000 turns needs a gain past 16 bits at every PGA; phase C has no transformer.
  write_file(R"({"version":1,"records":[{"phase":"A","turns":6000},{"phase":"C","turns":2000}]})");
  this->rig->boot();

  EXPECT_TRUE(this->rig->settings.stored(0));
  EXPECT_FALSE(this->rig->settings.applied(0));
  EXPECT_EQ(this->rig->settings.active(0).turns, 3000);
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  EXPECT_TRUE(log().has_warning("the meter refused phase A's record; it is kept"));
  EXPECT_TRUE(log().has_warning("phase C has no current transformer; its record is kept"));

  // A change on another phase writes the file with both records still in it.
  std::string error;
  ASSERT_EQ(this->rig->settings.change(1, turns(1500), &error), OK) << error;
  JsonDocument doc = parse(read_file());
  ASSERT_EQ(doc["records"].size(), 3u);
  EXPECT_EQ(doc["records"][0]["phase"].as<std::string>(), "A");
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 6000);
  EXPECT_EQ(doc["records"][2]["phase"].as<std::string>(), "C");
  EXPECT_TRUE(this->rig->settings.applied(1));

  // A change on the phase settles it.
  ASSERT_EQ(this->rig->settings.change(0, turns(2000), &error), OK) << error;
  EXPECT_TRUE(this->rig->settings.applied(0));
  EXPECT_EQ(this->gain(0), 65327);
}

TEST_F(Settings, RetryingTheSameChangeWritesTheFileItMissed) {
  this->rig->boot();
  this->rig->settings.writes = {false};

  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(2000), &error), FAILED);
  EXPECT_FALSE(file_exists());

  // The same change again: the record already holds it, the file does not.
  ASSERT_EQ(this->rig->settings.change(0, turns(2000), &error), OK) << error;
  JsonDocument doc = parse(read_file());
  ASSERT_EQ(doc["records"].size(), 1u);
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 2000);
}

TEST_F(Settings, AChangeTheFileDoesNotTakeRunsUntilALaterSave) {
  this->rig->boot();
  this->rig->settings.writes = {false};

  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(2000), &error), FAILED);
  EXPECT_EQ(error, "meter.json was not written; the change runs until the next reboot");
  // The chip runs it, the record holds it, the disk does not.
  EXPECT_EQ(this->gain(0), 65327);
  EXPECT_TRUE(this->rig->settings.stored(0));
  EXPECT_TRUE(this->rig->settings.applied(0));
  EXPECT_EQ(this->rig->turns_a.state, 2000);
  EXPECT_FALSE(file_exists());
  EXPECT_TRUE(log().has_warning("phase A's change lasts until the next reboot unless a later save succeeds"));

  // The next save that succeeds keeps it.
  ASSERT_EQ(this->rig->settings.change(1, turns(1500), &error), OK) << error;
  JsonDocument doc = parse(read_file());
  ASSERT_EQ(doc["records"].size(), 2u);
  EXPECT_EQ(doc["records"][0]["phase"].as<std::string>(), "A");
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 2000);
}

TEST_F(Settings, AResetTheFileDoesNotTakeRunsUntilALaterSave) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->boot();
  this->rig->settings.writes = {false};

  std::string error;
  EXPECT_EQ(this->rig->settings.reset(0, &error), FAILED);
  EXPECT_EQ(error, "meter.json was not written; the change runs until the next reboot");
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_FALSE(this->rig->settings.stored(0));
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  EXPECT_NE(read_file().find("2000"), std::string::npos);

  ASSERT_EQ(this->rig->settings.change(1, turns(1500), &error), OK) << error;
  JsonDocument doc = parse(read_file());
  ASSERT_EQ(doc["records"].size(), 1u);
  EXPECT_EQ(doc["records"][0]["phase"].as<std::string>(), "B");
}

TEST_F(Settings, APartialChangeOverARecordTheChipDoesNotRunStartsFromWhatRuns) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":6000,"phase_shift":0.2}]})");
  this->rig->boot();
  ASSERT_FALSE(this->rig->settings.applied(0));

  PhaseRecord pga;
  pga.pga = 2;
  std::string error;
  ASSERT_EQ(this->rig->settings.change(0, pga, &error), OK) << error;
  // The turns and the shift are the ones that ran, the YAML's, not the record's 6000 and 0.2.
  const auto setting = this->rig->settings.setting(0);
  EXPECT_EQ(setting.turns, 3000);
  EXPECT_EQ(setting.phase_shift, 0);
  EXPECT_EQ(setting.pga, 2);
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_EQ(this->pga(0), 2);
  JsonDocument doc = parse(read_file());
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 3000);
  EXPECT_EQ(doc["records"][0]["phase_shift"].as<float>(), 0);
  EXPECT_EQ(doc["records"][0]["pga"].as<std::string>(), "4x");
}

TEST_F(Settings, AMeterThatFailedSetupKeepsTheRecordsUnapplied) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->meter.set_host_target(nullptr);  // the chip does not answer
  this->rig->boot();

  ASSERT_TRUE(this->rig->meter.is_failed());
  EXPECT_TRUE(this->rig->settings.stored(0));
  EXPECT_TRUE(log().has_warning("phase A not applied, the meter failed setup"));
  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(1000), &error), FAILED);
  EXPECT_EQ(error, "The meter failed its setup; nothing was written");
  EXPECT_EQ(this->rig->settings.setting(0).turns, 2000);
  // What is shown is the YAML value, with the record marked not applied.
  EXPECT_FALSE(this->rig->settings.applied(0));
  EXPECT_EQ(this->rig->settings.active(0).turns, 3000);
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  // Nothing reached the chip, so there was nothing to put back.
  EXPECT_FALSE(log().has_error("did not go back"));
}

// --- Changes ---

TEST_F(Settings, AChangeGoesToTheChipThenToTheFile) {
  this->rig->boot();

  std::string error;
  ASSERT_EQ(this->rig->settings.change(0, turns(2000), &error), OK) << error;
  EXPECT_EQ(this->gain(0), 65327);
  EXPECT_EQ(this->pga(0), 1);
  EXPECT_EQ(this->rig->turns_a.state, 2000);
  JsonDocument doc = parse(read_file());
  EXPECT_EQ(doc["version"].as<int>(), 1);
  ASSERT_EQ(doc["records"].size(), 1u);
  EXPECT_EQ(doc["records"][0]["phase"].as<std::string>(), "A");
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 2000);
  // Only what the user changed: the rest follows the YAML.
  EXPECT_TRUE(doc["records"][0]["phase_shift"].isUnbound());
  EXPECT_TRUE(doc["records"][0]["pga"].isUnbound());

  PhaseRecord pga;
  pga.pga = 2;
  ASSERT_EQ(this->rig->settings.change(0, pga, &error), OK) << error;
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->gain(0), 32663);  // 48995 x 2000 / 3000 at 4X
  doc = parse(read_file());
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 2000);
  EXPECT_EQ(doc["records"][0]["pga"].as<std::string>(), "4x");
}

TEST_F(Settings, ARefusedChangeLeavesTheChipTheRecordAndTheFile) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->boot();
  this->rig->chip.clear_writes();

  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(6000), &error), REFUSED);
  EXPECT_EQ(error, "The meter refused phase A at 6000.00 turns, phase shift 0.000, PGA auto; the device log says why");
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_EQ(this->rig->settings.setting(0).turns, 2000);
  EXPECT_EQ(read_file().find("6000"), std::string::npos);
  EXPECT_EQ(this->rig->turns_a.state, 2000);

  // 3000 turns at a set 2X: 97990, past 16 bits.
  PhaseRecord pga;
  pga.pga = 1;
  EXPECT_EQ(this->rig->settings.change(1, pga, &error), REFUSED);
  EXPECT_EQ(this->rig->settings.setting(1).pga, 2);
}

TEST_F(Settings, AValueOutOfRangeIsRefusedBeforeTheMeterSeesIt) {
  this->rig->boot();
  this->rig->chip.clear_writes();

  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(0), &error), REFUSED);
  EXPECT_EQ(error, "'turns' must be above 0 and at most 100000");
  EXPECT_EQ(this->rig->settings.change(0, turns(100000.5f), &error), REFUSED);
  EXPECT_EQ(this->rig->settings.change(0, turns(NAN), &error), REFUSED);
  PhaseRecord shift;
  shift.phase_shift = INFINITY;
  EXPECT_EQ(this->rig->settings.change(0, shift, &error), REFUSED);
  EXPECT_EQ(error, "'phase_shift' must be a number of degrees");
  PhaseRecord pga;
  pga.pga = 3;
  EXPECT_EQ(this->rig->settings.change(0, pga, &error), REFUSED);
  EXPECT_EQ(error, "'pga' must be auto, 1x, 2x or 4x");
  EXPECT_EQ(this->rig->settings.change(0, PhaseRecord{}, &error), REFUSED);
  EXPECT_EQ(error, "Nothing to change: give turns, phase_shift or pga");
  EXPECT_EQ(this->rig->settings.change(2, turns(2000), &error), REFUSED);
  EXPECT_EQ(error, "Phase C has no current transformer");
  EXPECT_EQ(this->rig->settings.change(7, turns(2000), &error), REFUSED);
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_FALSE(file_exists());
}

TEST_F(Settings, AWriteTheChipDoesNotReadBackIsUndone) {
  this->rig->boot();
  this->rig->chip.stick(atm90e32::ATM90E32_REGISTER_IGAINA);

  std::string error;
  EXPECT_EQ(this->rig->settings.change(0, turns(2000), &error), FAILED);
  EXPECT_EQ(error, "The meter did not take phase A's setting; the device log says why");
  // The meter's model and the chip are back where they were, and nothing was stored.
  EXPECT_EQ(this->rig->meter.get_current_transformer(0).turns, 3000);
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_FALSE(this->rig->settings.stored(0));
  // The chip goes first: a write it does not take never reaches the file.
  EXPECT_FALSE(file_exists());
}

TEST_F(Settings, AResetDropsTheRecordAndWritesTheYamlValues) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":1000,"pga":"1x"},{"phase":"B","turns":1500}]})");
  this->rig->boot();
  ASSERT_EQ(this->pga(0), 0);

  std::string error;
  ASSERT_EQ(this->rig->settings.reset(0, &error), OK) << error;
  EXPECT_FALSE(this->rig->settings.stored(0));
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  EXPECT_EQ(std::string(this->rig->pga_a.current_option().c_str()), "auto");
  JsonDocument doc = parse(read_file());
  ASSERT_EQ(doc["records"].size(), 1u);
  EXPECT_EQ(doc["records"][0]["phase"].as<std::string>(), "B");

  // A phase with nothing stored has nothing to save.
  ASSERT_EQ(this->rig->settings.reset(0, &error), OK);
  EXPECT_EQ(parse(read_file())["records"].size(), 1u);
  EXPECT_EQ(this->rig->settings.reset(2, &error), REFUSED);
  EXPECT_EQ(error, "Phase C has no current transformer");
}

TEST_F(Settings, AResetTheChipRefusesKeepsTheRecordAndReportsWhatRuns) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":3500}]})");
  this->rig->boot();
  ASSERT_TRUE(this->rig->settings.stored(0));  // 3500 turns stays at 4X: gain 57161
  const uint16_t gain_3500 = this->gain(0);
  // The current gain register keeps what it holds: the YAML gain does not read back.
  this->rig->chip.stick(atm90e32::ATM90E32_REGISTER_IGAINA);

  std::string error;
  EXPECT_EQ(this->rig->settings.reset(0, &error), FAILED);

  EXPECT_TRUE(this->rig->settings.stored(0));
  EXPECT_EQ(this->gain(0), gain_3500);
  EXPECT_EQ(this->rig->settings.active(0).turns, 3500);
  EXPECT_EQ(this->rig->turns_a.state, 3500);
  EXPECT_NE(read_file().find("3500"), std::string::npos);
}

// --- The entities ---

TEST_F(Settings, AnEntityChangeIsWrittenAndStored) {
  this->rig->boot();

  this->rig->turns_a.make_call().set_value(2000).perform();
  EXPECT_EQ(this->gain(0), 65327);
  EXPECT_EQ(this->rig->turns_a.state, 2000);
  this->rig->shift_a.make_call().set_value(0.25f).perform();
  EXPECT_EQ(this->phi(0), C::phase_compensation_register(0.25f, 50));
  this->rig->pga_a.make_call().set_option("4x").perform();
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->gain(0), 32663);
  EXPECT_EQ(std::string(this->rig->pga_a.current_option().c_str()), "4x");
  JsonDocument doc = parse(read_file());
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 2000);
  EXPECT_FLOAT_EQ(doc["records"][0]["phase_shift"].as<float>(), 0.25f);
  EXPECT_EQ(doc["records"][0]["pga"].as<std::string>(), "4x");
}

TEST_F(Settings, AnEntityTheMeterRefusesShowsTheValueInForce) {
  this->rig->boot();

  this->rig->turns_a.make_call().set_value(6000).perform();
  EXPECT_EQ(this->rig->turns_a.state, 3000);
  EXPECT_EQ(this->gain(0), 48995);
  // 7000 turns at phase B's 4X: past 16 bits.
  this->rig->turns_b.make_call().set_value(7000).perform();
  EXPECT_EQ(this->rig->turns_b.state, 3000);
  EXPECT_FALSE(file_exists());
}

TEST_F(Settings, APgaTheMeterRefusesShowsTheOptionInForce) {
  this->rig->boot();

  // 1X at 3000 turns needs a gain of 195980: the meter refuses it.
  this->rig->pga_a.make_call().set_option("1x").perform();
  EXPECT_EQ(std::string(this->rig->pga_a.current_option().c_str()), "auto");
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_FALSE(file_exists());
}

TEST_F(Settings, WithoutStorageAChangeStillAppliesAndSaysItWillNotLast) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  // No mount: the keeper fails at setup and reads nothing.
  this->rig->meter.setup();
  this->rig->keeper.setup();
  this->rig->settings.setup();
  ASSERT_FALSE(this->rig->settings.can_save());
  EXPECT_FALSE(this->rig->settings.stored(0));

  std::string error;
  ASSERT_EQ(this->rig->settings.change(0, turns(1000), &error), OK) << error;
  EXPECT_EQ(this->gain(0), 65327);
  EXPECT_EQ(this->pga(0), 0);
  EXPECT_TRUE(log().has_warning("phase A's change lasts until the next reboot only"));
  EXPECT_NE(read_file().find("2000"), std::string::npos);
}

}  // namespace
}  // namespace esphome::meter_settings::testing
