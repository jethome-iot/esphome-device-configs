// The vectors of the format, from jethome-iot/jeefs (vectors/README.md): every EEPROM image read
// through the whole stack, and every file through the parser alone.

#include <ArduinoJson.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <set>

#include "common.h"

namespace esphome::meter_calibration::testing {
namespace {

Outcome expected_outcome(const std::string &name) {
  if (name == "ok")
    return Outcome::OK;
  if (name == "no_record")
    return Outcome::NO_RECORD;
  if (name == "corrupt")
    return Outcome::CORRUPT;
  if (name == "unsupported")
    return Outcome::UNSUPPORTED;
  if (name == "foreign")
    return Outcome::FOREIGN;
  ADD_FAILURE() << "unknown outcome " << name;
  return Outcome::UNREADABLE;
}

JsonDocument cases() {
  JsonDocument doc;
  const std::string text = vector_text("cases.json");
  EXPECT_FALSE(deserializeJson(doc, text));
  return doc;
}

TEST(Vectors, TheCasesAreForThisFirmwaresBoard) {
  const JsonDocument doc = cases();
  EXPECT_STREQ(doc["reader_board_model"].as<const char *>(), "JXD-D3-PM3-3");
  EXPECT_EQ(doc["image_size"].as<int>(), 8192);
  EXPECT_EQ(doc["cases"].size(), 40u);
}

TEST(Vectors, EveryImageEndsInItsCasesOutcome) {
  const JsonDocument doc = cases();
  for (JsonObjectConst c : doc["cases"].as<JsonArrayConst>()) {
    const std::string name = c["name"].as<const char *>();
    SCOPED_TRACE(name);
    const Outcome expected = expected_outcome(c["expected"].as<const char *>());
    auto rig = boot_image(name);
    EXPECT_EQ(rig->calibration.get_outcome(), expected);
    EXPECT_EQ(rig->calibration.is_applied(), expected == Outcome::OK);
  }
}

// The outcome of each file's bytes alone (steps 6-10), from every case that changes nothing but
// the file: a case that damages the image, or sets its header, judges the image, not the file. A
// foreign file is foreign only against a board header and a board model, which the file does not
// have, so alone it parses.
TEST(Vectors, EveryFileParsesToItsOutcome) {
  static const char *const IMAGE_KEYS[] = {"blank",      "damage",         "set_byte",     "set_link",
                                           "fs_version", "header_version", "board_serial", "file_hex_fill"};
  const JsonDocument doc = cases();
  std::set<std::string> covered;
  for (JsonObjectConst c : doc["cases"].as<JsonArrayConst>()) {
    if (c["file"].isNull())
      continue;
    const std::string file = c["file"].as<const char *>();
    const bool alone =
        std::none_of(std::begin(IMAGE_KEYS), std::end(IMAGE_KEYS), [&c](const char *key) { return !c[key].isNull(); });
    if (!alone)
      continue;
    Outcome expected = expected_outcome(c["expected"].as<const char *>());
    if (expected == Outcome::FOREIGN)
      expected = Outcome::OK;
    SCOPED_TRACE(file);
    EXPECT_EQ(parse(vector_text("files/" + file)), expected);
    covered.insert(file);
  }
  // Every file the vectors carry is judged alone by some case, but serial_32.json, whose case
  // also sets the header's serial.
  std::set<std::string> on_disk;
  for (const auto &entry : std::filesystem::directory_iterator("vectors/files"))
    on_disk.insert(entry.path().filename().string());
  on_disk.erase("serial_32.json");
  EXPECT_EQ(covered, on_disk);
  EXPECT_EQ(parse(vector_text("files/serial_32.json")), Outcome::OK);
}

TEST(Vectors, FullCarriesEveryKeyAsWritten) {
  MeterCal cal;
  ASSERT_EQ(parse(vector_text("files/full.json"), &cal), Outcome::OK);
  EXPECT_EQ(cal.board_model, "JXD-D3-PM3-3");
  EXPECT_EQ(cal.board_revision, "1.2");
  EXPECT_EQ(cal.board_serial, "PM33-2026-000123");
  EXPECT_EQ(cal.station_id, "VECTOR-ST01");
  EXPECT_EQ(cal.ref_instrument_id, "REF-0042");
  EXPECT_EQ(cal.ref_voltage_mv, 230000);
  EXPECT_EQ(cal.ref_current_ua, 5000);
  EXPECT_EQ(cal.i_scale_ratio, 1000);
  EXPECT_EQ(cal.line_freq_hz, 50);
  EXPECT_TRUE(cal.line_verified);
  EXPECT_DOUBLE_EQ(cal.ambient_temp_c, -1.5);
  EXPECT_EQ(cal.timestamp_unix_s, 1796169600);
  EXPECT_EQ(cal.operator_code, 7);
  EXPECT_EQ(cal.pga_gain, (Triple<uint8_t>{2, 2, 4}));
  ASSERT_TRUE(cal.ugain.has_value() && cal.igain.has_value());
  EXPECT_EQ(*cal.ugain, (Triple<uint16_t>{39470, 39512, 39388}));
  EXPECT_EQ(*cal.igain, (Triple<uint16_t>{31600, 31655, 31540}));
  EXPECT_EQ(*cal.uoffset, (Triple<int16_t>{-12, 0, 7}));
  EXPECT_EQ(*cal.ioffset, (Triple<int16_t>{-3, -5, 2}));
  EXPECT_EQ(*cal.poffset, (Triple<int16_t>{-40, 15, 0}));
  EXPECT_EQ(*cal.qoffset, (Triple<int16_t>{9, -22, -1}));
  EXPECT_EQ(*cal.pqgain, (Triple<int16_t>{-120, 64, 0}));
  EXPECT_EQ(*cal.phi_cycles, (Triple<int16_t>{57, -17, 0}));
  EXPECT_EQ(cal.plconst.value_or(0), 140625000u);
  ASSERT_TRUE(cal.err_pf1_pct.has_value() && cal.err_pf05l_pct.has_value() && cal.err_worst_pct.has_value());
  EXPECT_FLOAT_EQ((*cal.err_pf1_pct)[0], 0.03f);
  EXPECT_FLOAT_EQ((*cal.err_pf1_pct)[2], 0.0f);  // an integer is a number too
  EXPECT_FLOAT_EQ((*cal.err_worst_pct)[1], -0.17f);
}

TEST(Vectors, MinimalCalibratedNoGroup) {
  MeterCal cal;
  ASSERT_EQ(parse(vector_text("files/minimal.json"), &cal), Outcome::OK);
  EXPECT_EQ(cal.pga_gain, (Triple<uint8_t>{1, 1, 1}));
  EXPECT_FALSE(cal.line_verified);
  EXPECT_EQ(cal.ref_instrument_id, "");
  EXPECT_FALSE(cal.ugain.has_value() || cal.igain.has_value() || cal.uoffset.has_value() || cal.ioffset.has_value() ||
               cal.poffset.has_value() || cal.qoffset.has_value() || cal.pqgain.has_value() ||
               cal.phi_cycles.has_value() || cal.plconst.has_value() || cal.err_pf1_pct.has_value());
}

}  // namespace
}  // namespace esphome::meter_calibration::testing
