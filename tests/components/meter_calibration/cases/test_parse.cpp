// The parser past the vectors: what RFC 8259 and the version 1 schema refuse, and the order of
// the read procedure's steps 6-11 where two of them would disagree.

#include "common.h"

namespace esphome::meter_calibration::testing {
namespace {

TEST(Encoding, ErasedOrZeroedBytesAreNoRecord) {
  EXPECT_EQ(parse(std::string(64, '\xFF')), Outcome::NO_RECORD);
  EXPECT_EQ(parse(std::string(64, '\0')), Outcome::NO_RECORD);
}

TEST(Encoding, MoreThan2048BytesIsCorruptEvenAsValidJson) {
  const std::string text = vector_text("files/full.json");
  EXPECT_EQ(parse(text + std::string(MAX_FILE_SIZE - text.size(), ' ')), Outcome::OK);
  EXPECT_EQ(parse(text + std::string(MAX_FILE_SIZE - text.size() + 1, ' ')), Outcome::CORRUPT);
}

TEST(Encoding, WhitespaceBetweenTokensIsAccepted) {
  EXPECT_EQ(parse(full_with("{\"format_version\":1,", "{ \r\n\t\"format_version\" : 1 ,\n")), Outcome::OK);
}

// A heap that cannot hold the document says nothing about the file: it is not corrupt.
TEST(Encoding, AParserOutOfHeapIsUnreadable) {
  struct NoHeap : ArduinoJson::Allocator {
    void *allocate(size_t) override { return nullptr; }
    void deallocate(void *ptr) override { free(ptr); }
    void *reallocate(void *, size_t) override { return nullptr; }
  } no_heap;
  const std::string text = vector_text("files/full.json");
  MeterCal cal;
  std::string why;
  EXPECT_EQ(parse_file(reinterpret_cast<const uint8_t *>(text.data()), text.size(), cal, why, &no_heap),
            Outcome::UNREADABLE);
  EXPECT_EQ(why, "no memory to parse it");
}

// What ArduinoJson reads although JSON does not have it.
TEST(Encoding, JsonOnlyArduinoJsonReadsIsCorrupt) {
  std::string why;
  EXPECT_EQ(parse(vector_text("files/full.json") + "x", nullptr, &why), Outcome::CORRUPT);
  EXPECT_EQ(why, "not JSON: bytes after the value");
  EXPECT_EQ(parse(vector_text("files/full.json") + "{}"), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"station_id\":\"VECTOR-ST01\"", "'station_id':'VECTOR-ST01'")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"station_id\":", "station_id:")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"operator_code\":7", "\"operator_code\":07")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"pqgain\":[-120,64,0]", "\"pqgain\":[-120,64,0,]")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"station_id\":\"VECTOR-ST01\"", "\"station_id\":\"VECTOR\tST01\"")), Outcome::CORRUPT);
}

TEST(Encoding, ADuplicateKeyIsCorruptAtAnyLevel) {
  std::string why;
  EXPECT_EQ(parse(full_with("\"operator_code\":7,", "\"operator_code\":7,\"operator_code\":7,"), nullptr, &why),
            Outcome::CORRUPT);
  EXPECT_EQ(why, "a duplicate key");
  EXPECT_EQ(parse(full_with("\"pqgain\":[-120,64,0],", "\"pqgain\":[-120,64,0],\"pqgain\":[1,2,3],")),
            Outcome::CORRUPT);
  // The same key spelled with an escape is the same key.
  EXPECT_EQ(parse(full_with("\"operator_code\":7,", "\"operator_code\":7,\"operator_c\\u006fde\":7,")),
            Outcome::CORRUPT);
}

TEST(Encoding, TheRootIsAnObject) {
  EXPECT_EQ(parse("[1,2,3]"), Outcome::CORRUPT);
  EXPECT_EQ(parse("1"), Outcome::CORRUPT);
}

// Step 7 reads UTF-8; steps 8 and 9 come before the schema, which wants printable ASCII. A future
// version may well carry non-ASCII text, and must still read as unsupported, not corrupt.
TEST(Encoding, Utf8TextIsJsonAndInvalidUtf8IsNot) {
  const std::string cyrillic = "\"station_id\":\"\xD0\xA1\xD1\x82\xD0\xB5\xD0\xBD\xD0\xB4\"";
  EXPECT_EQ(parse(full_with("\"station_id\":\"VECTOR-ST01\"", cyrillic)), Outcome::CORRUPT);
  std::string v2 = full_with("\"station_id\":\"VECTOR-ST01\"", cyrillic);
  v2.replace(v2.find("\"format_version\":1"), 18, "\"format_version\":2");
  EXPECT_EQ(parse(v2), Outcome::UNSUPPORTED);
  std::string bad = v2;
  bad.replace(bad.find("\xD0\xA1"), 2, "\xC0\xA1");  // an overlong form
  EXPECT_EQ(parse(bad), Outcome::CORRUPT);
}

// A version 2 file around one value: unsupported when the value is JSON, corrupt when it is not.
std::string v2_with(const std::string &value) { return "{\"format_version\":2,\"x\":" + value + "}"; }

TEST(Encoding, EveryJsonValueShapeIsCheckedBeforeTheVersion) {
  for (const char *good : {"\"a\\\"b\\\\c\\/d\\b\\f\\n\\r\\t\\u12aF\"", "-0", "0.5", "-1.25e+3", "1E-2", "true",
                           "false", "null", "[]", "{}", "[[[[[1]]]]]", "\"\xF0\x9F\x98\x80\""}) {
    SCOPED_TRACE(good);
    EXPECT_EQ(parse(v2_with(good)), Outcome::UNSUPPORTED);
  }
  for (const char *bad : {"\"\\x\"",
                          "\"\\u12G4\"",
                          "\"\\u12\"",
                          "1.",
                          "-",
                          "1e",
                          "1e+",
                          "+1",
                          ".5",
                          "01",
                          "tru",
                          "nul",
                          "[1 2]",
                          "[1,]",
                          "{\"a\"}",
                          "{\"a\":1,}",
                          "\"\xED\xA0\x80\"",
                          "\"\xF4\x90\x80\x80\"",
                          "\"\xE2\x82\"",
                          "\"\xF8\x88\x80\x80\x80\"",
                          "\"abc"}) {
    SCOPED_TRACE(bad);
    EXPECT_EQ(parse(v2_with(bad)), Outcome::CORRUPT);
  }
}

TEST(Encoding, NestingPastSixteenLevelsIsCorrupt) {
  EXPECT_EQ(parse(v2_with(std::string(14, '[') + std::string(14, ']'))), Outcome::UNSUPPORTED);
  EXPECT_EQ(parse(v2_with(std::string(16, '[') + std::string(16, ']'))), Outcome::CORRUPT);
}

TEST(Schema, ANulInAStringIsNotPrintableText) {
  EXPECT_EQ(parse(full_with("\"board_serial\":\"PM33-2026-000123\"", "\"board_serial\":\"PM33\\u0000-2026\"")),
            Outcome::CORRUPT);
}

TEST(Version, AnUnknownVersionIsUnsupportedWhateverElseTheFileHolds) {
  std::string why;
  EXPECT_EQ(parse("{\"format_version\":2,\"anything\":true}", nullptr, &why), Outcome::UNSUPPORTED);
  EXPECT_EQ(why, "format version 2");
}

TEST(Version, AVersionThatIsNotAnIntegerIsCorrupt) {
  EXPECT_EQ(parse(full_with("\"format_version\":1", "\"format_version\":1.0")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"format_version\":1", "\"format_version\":\"1\"")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"format_version\":1", "\"format_version\":true")), Outcome::CORRUPT);
  EXPECT_EQ(parse(full_with("\"format_version\":1,", "")), Outcome::CORRUPT);
}

TEST(Version, TheChipComesBeforeTheSchema) {
  EXPECT_EQ(parse("{\"format_version\":1,\"chip\":\"bl0906\"}"), Outcome::UNSUPPORTED);
  EXPECT_EQ(parse("{\"format_version\":1,\"chip\":7}"), Outcome::CORRUPT);
  EXPECT_EQ(parse("{\"format_version\":1}"), Outcome::CORRUPT);
}

TEST(Schema, AnUnknownKeyIsCorruptAtEitherLevel) {
  std::string why;
  EXPECT_EQ(parse(full_with("\"operator_code\":7,", "\"operator_code\":7,\"operator\":7,"), nullptr, &why),
            Outcome::CORRUPT);
  EXPECT_EQ(why, "unknown key 'operator'");
  EXPECT_EQ(parse(full_with("\"plconst\":", "\"pl_const\":"), nullptr, &why), Outcome::CORRUPT);
  EXPECT_EQ(why, "unknown key 'pl_const' in atm90e32as");
  // A NUL ends the key early in C, not in JSON.
  EXPECT_EQ(parse(full_with("\"operator_code\":7,", "\"operator_code\":7,\"chip\\u0000x\":1,")), Outcome::CORRUPT);
}

// A null is a value of the wrong type, not a key left out: a group with a null is not absent.
TEST(Schema, ANullOptionalKeyIsCorruptNotAbsent) {
  for (const auto &key : {std::make_pair("\"pqgain\":[-120,64,0]", "\"pqgain\":null"),
                          std::make_pair("\"plconst\":140625000", "\"plconst\":null"),
                          std::make_pair("\"ugain\":[39470,39512,39388],\"igain\":[31600,31655,31540]",
                                         "\"ugain\":null,\"igain\":null")}) {
    SCOPED_TRACE(key.second);
    EXPECT_EQ(parse(full_with(key.first, key.second)), Outcome::CORRUPT);
  }
}

TEST(Version, AChipNameWithANulInItIsAnotherChip) {
  EXPECT_EQ(parse(full_with("\"chip\":\"atm90e32as\"", "\"chip\":\"atm90e32as\\u0000x\"")), Outcome::UNSUPPORTED);
}

TEST(Schema, EveryRootKeyIsRequired) {
  for (const char *key :
       {"\"board_model\":\"JXD-D3-PM3-3\",", "\"board_revision\":\"1.2\",", "\"ref_voltage_mv\":230000,",
        "\"ref_current_ua\":5000,", "\"i_scale_ratio\":1000,", "\"line_freq_hz\":50,", "\"line_verified\":true,",
        "\"ambient_temp_c\":-1.5,", "\"station_id\":\"VECTOR-ST01\",", "\"ref_instrument_id\":\"REF-0042\",",
        "\"timestamp_unix_s\":1796169600,", "\"operator_code\":7,"}) {
    SCOPED_TRACE(key);
    EXPECT_EQ(parse(full_with(key, "")), Outcome::CORRUPT);
  }
  EXPECT_EQ(parse(full_with("\"pga_gain\":[2,2,4],", "")), Outcome::CORRUPT);
}

TEST(Schema, ValuesOfTheWrongTypeOrOutOfRangeAreCorrupt) {
  const struct {
    const char *from;
    const char *to;
  } cases[] = {
      {"\"board_model\":\"JXD-D3-PM3-3\"", "\"board_model\":\"\""},
      {"\"board_serial\":\"PM33-2026-000123\"", "\"board_serial\":\"PM33-2026-000123-0123456789-01234\""},
      {"\"station_id\":\"VECTOR-ST01\"", "\"station_id\":\"VECTOR\\u0001ST01\""},
      {"\"ref_voltage_mv\":230000", "\"ref_voltage_mv\":0"},
      {"\"ref_current_ua\":5000", "\"ref_current_ua\":5000.5"},
      {"\"i_scale_ratio\":1000", "\"i_scale_ratio\":1e3"},
      {"\"line_freq_hz\":50", "\"line_freq_hz\":55"},
      {"\"line_verified\":true", "\"line_verified\":1"},
      {"\"ambient_temp_c\":-1.5", "\"ambient_temp_c\":\"-1.5\""},
      {"\"timestamp_unix_s\":1796169600", "\"timestamp_unix_s\":-1"},
      {"\"operator_code\":7", "\"operator_code\":null"},
      {"\"pga_gain\":[2,2,4]", "\"pga_gain\":[2,3,4]"},
      {"\"pga_gain\":[2,2,4]", "\"pga_gain\":[2,2]"},
      {"\"ugain\":[39470,39512,39388]", "\"ugain\":[0,39512,39388]"},
      {"\"igain\":[31600,31655,31540]", "\"igain\":[31600,65536,31540]"},
      {"\"uoffset\":[-12,0,7]", "\"uoffset\":[-32769,0,7]"},
      {"\"pqgain\":[-120,64,0]", "\"pqgain\":[-120,64,true]"},
      {"\"phi_cycles\":[57,-17,0]", "\"phi_cycles\":[256,-17,0]"},
      {"\"plconst\":140625000", "\"plconst\":0"},
      {"\"plconst\":140625000", "\"plconst\":4294967296"},
      {"\"err_pf1_pct\":[0.03,-0.02,0]", "\"err_pf1_pct\":[0.03,\"-0.02\",0]"},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.to);
    EXPECT_EQ(parse(full_with(c.from, c.to)), Outcome::CORRUPT);
  }
}

// The body is the root's last member, so it can be replaced whole and the file stay JSON.
TEST(Schema, ABodyThatIsNotAnObjectIsCorrupt) {
  const std::string text = vector_text("files/full.json");
  const size_t at = text.find("\"atm90e32as\":{");
  ASSERT_NE(at, std::string::npos);
  for (const char *body : {"[]", "7", "\"atm90e32as\""}) {
    SCOPED_TRACE(body);
    std::string why;
    EXPECT_EQ(parse(text.substr(0, at) + "\"atm90e32as\":" + body + "}", nullptr, &why), Outcome::CORRUPT);
    EXPECT_EQ(why, "'atm90e32as' is not an object");
  }
}

TEST(Schema, TheExtremesOfEachRangeAreAccepted) {
  EXPECT_EQ(parse(full_with("\"board_serial\":\"PM33-2026-000123\"",
                            "\"board_serial\":\"PM33-2026-000123-0123456789-0123\"")),
            Outcome::OK);
  EXPECT_EQ(parse(full_with("\"ugain\":[39470,39512,39388]", "\"ugain\":[1,65535,39388]")), Outcome::OK);
  EXPECT_EQ(parse(full_with("\"uoffset\":[-12,0,7]", "\"uoffset\":[-32768,32767,7]")), Outcome::OK);
  EXPECT_EQ(parse(full_with("\"phi_cycles\":[57,-17,0]", "\"phi_cycles\":[255,-255,0]")), Outcome::OK);
  EXPECT_EQ(parse(full_with("\"plconst\":140625000", "\"plconst\":4294967295")), Outcome::OK);
  EXPECT_EQ(parse(full_with("\"line_freq_hz\":50", "\"line_freq_hz\":60")), Outcome::OK);
}

// The ranges fit fixed-width integers: u32 for the reference point and the operator, u16 for the
// current scale, i64 for the time.
TEST(Schema, TheIntegerBoundsAreTheFormats) {
  const struct {
    const char *from;
    const char *at_bound;
    const char *past_bound;
  } bounds[] = {
      {"\"ref_voltage_mv\":230000", "\"ref_voltage_mv\":4294967295", "\"ref_voltage_mv\":4294967296"},
      {"\"ref_current_ua\":5000", "\"ref_current_ua\":4294967295", "\"ref_current_ua\":4294967296"},
      {"\"i_scale_ratio\":1000", "\"i_scale_ratio\":65535", "\"i_scale_ratio\":65536"},
      {"\"operator_code\":7", "\"operator_code\":4294967295", "\"operator_code\":4294967296"},
      {"\"timestamp_unix_s\":1796169600", "\"timestamp_unix_s\":9223372036854775807",
       "\"timestamp_unix_s\":9223372036854775808"},
  };
  for (const auto &b : bounds) {
    SCOPED_TRACE(b.past_bound);
    EXPECT_EQ(parse(full_with(b.from, b.at_bound)), Outcome::OK);
    EXPECT_EQ(parse(full_with(b.from, b.past_bound)), Outcome::CORRUPT);
  }
}

TEST(Schema, AGroupNeedsBothItsKeys) {
  for (const char *key : {"\"ugain\":[39470,39512,39388],", "\"igain\":[31600,31655,31540],", "\"uoffset\":[-12,0,7],",
                          "\"ioffset\":[-3,-5,2],", "\"poffset\":[-40,15,0],", "\"qoffset\":[9,-22,-1],"}) {
    SCOPED_TRACE(key);
    EXPECT_EQ(parse(full_with(key, "")), Outcome::CORRUPT);
  }
  // The single-key groups and the optional keys may each be left out.
  for (const char *key : {"\"pqgain\":[-120,64,0],", "\"phi_cycles\":[57,-17,0],", "\"plconst\":140625000,"}) {
    SCOPED_TRACE(key);
    EXPECT_EQ(parse(full_with(key, "")), Outcome::OK);
  }
}

TEST(Board, TheRecordIsThisBoardsOnAV4HeaderWithItsSerialAndModel) {
  MeterCal cal;
  ASSERT_EQ(parse(vector_text("files/full.json"), &cal), Outcome::OK);
  std::string why;
  EXPECT_EQ(check_board(cal, 4, "PM33-2026-000123", "JXD-D3-PM3-3", why), Outcome::OK);
  EXPECT_EQ(check_board(cal, 4, "PM33-2026-000123", "", why), Outcome::OK);
  EXPECT_EQ(check_board(cal, 3, "PM33-2026-000123", "", why), Outcome::FOREIGN);
  EXPECT_EQ(check_board(cal, 4, "PM33-2026-000124", "", why), Outcome::FOREIGN);
  EXPECT_EQ(check_board(cal, 4, "", "", why), Outcome::FOREIGN);
  EXPECT_EQ(check_board(cal, 4, "PM33-2026-000123", "JXD-D3-PM1-6", why), Outcome::FOREIGN);
  EXPECT_EQ(why, "it is for JXD-D3-PM3-3, this firmware for JXD-D3-PM1-6");
}

}  // namespace
}  // namespace esphome::meter_calibration::testing
