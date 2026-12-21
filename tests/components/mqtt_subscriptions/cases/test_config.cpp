#include "common.h"
#include <cstdio>
#include <cstdlib>

namespace esphome::mqtt_subscriptions::testing {

static std::string read_body(const std::string &body, SlotConfig &out) {
  JsonDocument doc = parse(body);
  return read_slot(doc.as<JsonObjectConst>(), Source::BODY, out);
}

static std::string read_entry(const std::string &entry, SlotConfig &out) {
  JsonDocument doc = parse(entry);
  return read_slot(doc.as<JsonObjectConst>(), Source::FILE, out);
}

TEST(SlotRecord, OmittedOptionalFieldsTakeTheirDefaults) {
  SlotConfig slot;
  ASSERT_EQ(read_body(R"({"slot":1,"enabled":true,"name":"Outdoor","topic":"z2m/out","kind":"sensor"})", slot), "");
  EXPECT_TRUE(slot.enabled);
  EXPECT_EQ(slot.name, "Outdoor");
  EXPECT_EQ(slot.topic, "z2m/out");
  EXPECT_EQ(slot.kind, SlotKind::SENSOR);
  EXPECT_EQ(slot.json_path, "");
  EXPECT_EQ(slot.unit, "");
  EXPECT_EQ(slot.decimals, 1);
  EXPECT_EQ(slot.payload_on, "ON");
  EXPECT_EQ(slot.payload_off, "OFF");
}

TEST(SlotRecord, TheBodyNeedsEnabledAndKind) {
  SlotConfig slot;
  EXPECT_EQ(read_body(R"({"name":"A","topic":"t","kind":"sensor"})", slot), "'enabled' must be true or false");
  EXPECT_EQ(read_body(R"({"enabled":true,"name":"A","topic":"t"})", slot),
            "'kind' must be 'sensor', 'binary_sensor' or 'text_sensor'");
  // Name and topic are judged by validation, which calls them required.
  EXPECT_EQ(read_body(R"({"enabled":false,"kind":"text_sensor"})", slot), "");
}

TEST(SlotRecord, AWrongTypeIsRefusedInKeyOrder) {
  SlotConfig slot;
  EXPECT_EQ(read_body(R"({"enabled":1,"name":2})", slot), "'enabled' must be true or false");
  EXPECT_EQ(read_body(R"({"name":2,"enabled":1})", slot), "'name' must be a string");
  for (const char *key : {"name", "topic", "json_path", "unit", "payload_on", "payload_off"}) {
    SCOPED_TRACE(key);
    const std::string body = std::string(R"({"enabled":true,"kind":"sensor",")") + key + R"(":null})";
    EXPECT_EQ(read_body(body, slot), std::string("'") + key + "' must be a string");
  }
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":"number"})", slot),
            "'kind' must be 'sensor', 'binary_sensor' or 'text_sensor'");
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":7})", slot),
            "'kind' must be 'sensor', 'binary_sensor' or 'text_sensor'");
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":"sensor","decimals":1.5})", slot),
            "'decimals' must be a whole number from 0 to 4");
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":"sensor","decimals":"1"})", slot),
            "'decimals' must be a whole number from 0 to 4");
}

// Read wide, so validation sees 260 and not the 4 a uint8_t would make of it.
TEST(SlotRecord, DecimalsAreNotWrapped) {
  SlotConfig slot;
  ASSERT_EQ(read_body(R"({"enabled":true,"name":"A","topic":"t","kind":"sensor","decimals":260})", slot), "");
  EXPECT_EQ(slot.decimals, 260);
  EXPECT_EQ(validate_slot(slot, {}), "'decimals' must be a whole number from 0 to 4");
}

TEST(SlotRecord, WhatAGetAnswersMayComeBack) {
  SlotConfig slot;
  EXPECT_EQ(read_body(R"({"slot":2,"enabled":false,"name":"A","topic":"t","kind":"sensor","pending":true,)"
                      R"("status":{"state":"ok"},"entity":null})",
                      slot),
            "");
}

TEST(SlotRecord, AnUnknownKeyIsRefusedInABodyAndSkippedInTheFile) {
  SlotConfig slot;
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":"sensor","qos":1})", slot), "'qos' is not a slot field");
  EXPECT_EQ(read_entry(R"({"slot":1,"enabled":true,"name":"A","topic":"t","kind":"sensor","qos":1})", slot), "");
  // The file's entries may leave out what they do not set.
  EXPECT_EQ(read_entry(R"({"slot":1,"topic":"t"})", slot), "");
  EXPECT_FALSE(slot.enabled);
}

TEST(SlotRecord, TheNameIsTrimmed) {
  SlotConfig slot;
  ASSERT_EQ(read_body(R"({"enabled":true,"name":"  Garage door \t","topic":"t","kind":"sensor"})", slot), "");
  EXPECT_EQ(slot.name, "Garage door");
  EXPECT_EQ(trim_ascii(" \r\n "), "");
}

// A body's string past its limit is kept one byte past it, so validation refuses it as it would
// the whole; a name is trimmed before, or the cut could leave spaces a trim would take.
TEST(SlotRecord, ABodysLongStringIsCutPastItsLimit) {
  SlotConfig slot;
  ASSERT_EQ(
      read_body(R"({"enabled":true,"name":")" + std::string(100, 'a') + R"(","topic":"t","kind":"sensor"})", slot), "");
  EXPECT_EQ(slot.name.size(), SLOT_NAME_MAX + 1);
  EXPECT_EQ(validate_slot(slot, {}), "'name' is over 32 bytes");
  const std::string spaced = "A" + std::string(40, ' ') + "B";
  ASSERT_EQ(read_body(R"({"enabled":true,"name":"  )" + spaced + R"(  ","topic":"t","kind":"sensor"})", slot), "");
  EXPECT_EQ(slot.name, spaced.substr(0, SLOT_NAME_MAX + 1));
  EXPECT_EQ(validate_slot(slot, {}), "'name' is over 32 bytes");
  ASSERT_EQ(
      read_body(R"({"enabled":true,"name":"N","topic":"t","kind":"sensor","unit":")" + std::string(40, 'u') + R"("})",
                slot),
      "");
  EXPECT_EQ(validate_slot(slot, {"°C"}), "'unit' is not one this firmware offers");
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":"sensor",")" + std::string(65, 'k') + R"(":1})", slot),
            "A key over 64 bytes is not a slot field");
  EXPECT_EQ(read_body(R"({"enabled":true,"kind":"sensor",")" + std::string(64, 'k') + R"(":1})", slot),
            "'" + std::string(64, 'k') + "' is not a slot field");
}

TEST(SlotRecord, NormalizeResetsWhatTheKindDoesNotUse) {
  SlotConfig sensor = slot_of("A", "t");
  sensor.unit = "°C";
  sensor.decimals = 2;
  sensor.payload_on = "open";
  sensor.normalize();
  EXPECT_EQ(sensor.unit, "°C");
  EXPECT_EQ(sensor.decimals, 2);
  EXPECT_EQ(sensor.payload_on, "ON");

  SlotConfig binary = slot_of("A", "t", SlotKind::BINARY_SENSOR);
  binary.unit = "°C";
  binary.decimals = 3;
  binary.payload_on = "open";
  binary.payload_off = "closed";
  binary.json_path = "contact";
  binary.normalize();
  EXPECT_EQ(binary.unit, "");
  EXPECT_EQ(binary.decimals, 1);
  EXPECT_EQ(binary.payload_on, "open");
  EXPECT_EQ(binary.payload_off, "closed");
  EXPECT_EQ(binary.json_path, "contact");

  SlotConfig text = slot_of("A", "t", SlotKind::TEXT_SENSOR);
  text.unit = "%";
  text.payload_off = "x";
  text.normalize();
  EXPECT_EQ(text.unit, "");
  EXPECT_EQ(text.payload_off, "OFF");

  // An empty slot is all defaults, so equality is plain field equality.
  SlotConfig empty = slot_of("A", "");
  empty.normalize();
  EXPECT_EQ(empty, SlotConfig{});
  EXPECT_FALSE(empty.enabled);
}

TEST(SlotRecord, EqualityIsEveryField) {
  const SlotConfig base = slot_of("A", "t", SlotKind::BINARY_SENSOR);
  EXPECT_EQ(base, base);
  std::vector<std::function<void(SlotConfig &)>> changes = {
      [](SlotConfig &s) { s.enabled = false; },   [](SlotConfig &s) { s.name = "B"; },
      [](SlotConfig &s) { s.topic = "u"; },       [](SlotConfig &s) { s.kind = SlotKind::SENSOR; },
      [](SlotConfig &s) { s.json_path = "a"; },   [](SlotConfig &s) { s.unit = "%"; },
      [](SlotConfig &s) { s.decimals = 2; },      [](SlotConfig &s) { s.payload_on = "1"; },
      [](SlotConfig &s) { s.payload_off = "0"; },
  };
  for (size_t i = 0; i < changes.size(); i++) {
    SCOPED_TRACE(i);
    SlotConfig other = base;
    changes[i](other);
    EXPECT_NE(base, other);
  }
}

TEST(SlotRecord, ARoundTripKeepsEveryField) {
  SlotConfig slot = slot_of("Garage door", "zigbee2mqtt/garage", SlotKind::BINARY_SENSOR);
  slot.json_path = "contact";
  slot.payload_on = "false";
  slot.payload_off = "true";
  JsonDocument doc;
  slot.to_json(doc.to<JsonObject>());
  SlotConfig back;
  ASSERT_EQ(read_slot(doc.as<JsonObjectConst>(), Source::BODY, back), "");
  EXPECT_EQ(back, slot);
  EXPECT_EQ(doc["kind"], "binary_sensor");
}

TEST(SlotFileFormat, OnlyNonEmptySlotsAreWrittenWithEveryField) {
  std::vector<SlotConfig> slots(4);
  slots[2] = slot_of("Garage", "g", SlotKind::TEXT_SENSOR);
  std::string text;
  ASSERT_EQ(serialize_file(slots, text), Serialized::OK);
  JsonDocument doc = parse(text);
  EXPECT_EQ(doc["version"], 1);
  ASSERT_EQ(doc["slots"].size(), 1u);
  JsonObject entry = doc["slots"][0];
  EXPECT_EQ(entry["slot"], 3);
  for (const char *key :
       {"enabled", "name", "topic", "kind", "json_path", "unit", "decimals", "payload_on", "payload_off"}) {
    SCOPED_TRACE(key);
    EXPECT_FALSE(entry[key].isNull());
  }
}

TEST(SlotFileFormat, ItReadsBackWhatItWrote) {
  std::vector<SlotConfig> slots(4);
  slots[0] = slot_of("Outdoor", "z2m/out");
  slots[0].unit = "°C";
  slots[0].json_path = "temperature";
  slots[3] = slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR);
  std::string text;
  ASSERT_EQ(serialize_file(slots, text), Serialized::OK);
  const SlotFile file = parse_file(text.data(), text.size(), 4);
  EXPECT_EQ(file.status, SlotFile::Status::OK);
  EXPECT_EQ(file.slots, slots);
}

// Counts its calls and refuses every one from the `fail_at`-th on (0-based): the heap running out
// at any point of a build. ArduinoJson's first call takes a whole pool, so a byte budget below
// a pool would fail only there and never reach the strings copied later.
class FailingAllocator : public ArduinoJson::Allocator {
 public:
  explicit FailingAllocator(size_t fail_at = SIZE_MAX) : fail_at_(fail_at) {}
  void *allocate(size_t size) override { return this->calls++ >= this->fail_at_ ? nullptr : std::malloc(size); }
  void deallocate(void *pointer) override { std::free(pointer); }
  void *reallocate(void *pointer, size_t size) override {
    return this->calls++ >= this->fail_at_ ? nullptr : std::realloc(pointer, size);
  }

  size_t calls{0};

 protected:
  size_t fail_at_;
};

// What serializeJson() would make of a document that ran out of memory is cut short: no text,
// wherever in the build the memory ran out.
TEST(SlotFileFormat, ADocumentThatRanOutOfMemoryGivesNoText) {
  std::vector<SlotConfig> slots(4);
  slots[0] = slot_of("Outdoor", "z2m/outdoor");
  slots[0].json_path = "temperature";
  slots[0].unit = "°C";
  slots[1] = slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR);
  FailingAllocator counting;
  {
    JsonDocument doc(&counting);
    std::string out;
    ASSERT_EQ(serialize_into(doc, slots, out), Serialized::OK);
    EXPECT_EQ(parse_file(out.data(), out.size(), 4).slots[1].name, "Door");
  }
  // The pool and the copied strings: a failure past the first call is one mid-build.
  ASSERT_GT(counting.calls, 2u);
  for (size_t fail_at = 0; fail_at < counting.calls; fail_at++) {
    SCOPED_TRACE(fail_at);
    FailingAllocator allocator(fail_at);
    JsonDocument doc(&allocator);
    std::string out = "untouched";
    EXPECT_EQ(serialize_into(doc, slots, out), Serialized::NO_MEMORY);
    EXPECT_EQ(out, "untouched");
  }
}

// The devices' slots, each as large as the rules let it be once written: '"' is the most a valid
// byte grows to in JSON, and an On/Off slot carries the most text. MAX_SLOTS of them stay under
// three quarters of FILE_MAX, so a rewritten file is never set aside whole at the next boot.
TEST(SlotFileFormat, EverySlotAtItsLargestFitsAReadWithRoomToSpare) {
  std::vector<SlotConfig> slots(MAX_SLOTS);
  for (size_t i = 0; i < slots.size(); i++) {
    const std::string code = {static_cast<char>('a' + i / 10), static_cast<char>('0' + i % 10)};
    SlotConfig &slot = slots[i];
    slot.enabled = true;
    slot.kind = SlotKind::BINARY_SENSOR;
    slot.name = std::string(SLOT_NAME_MAX - 2, '"') + code;
    slot.topic = std::string(TOPIC_MAX - 2, '"') + code;
    slot.json_path = std::string(JSON_PATH_MAX, '"');
    slot.payload_on = std::string(PAYLOAD_STATE_MAX - 1, '"') + "A";
    slot.payload_off = std::string(PAYLOAD_STATE_MAX - 1, '"') + "B";
    ASSERT_EQ(validate_slot(slot, {}), "") << i;
  }
  std::string text;
  ASSERT_EQ(serialize_file(slots, text), Serialized::OK);
  std::printf("subscriptions.json, %u slots at their largest: %zu bytes of %zu\n", static_cast<unsigned>(MAX_SLOTS),
              text.size(), FILE_MAX);
  EXPECT_LT(text.size(), FILE_MAX * 3 / 4);
  const SlotFile back = parse_file(text.data(), text.size(), MAX_SLOTS);
  EXPECT_EQ(back.status, SlotFile::Status::OK);
  EXPECT_EQ(back.slots, slots);
}

TEST(SlotFileFormat, WhatCannotBeReadIsUnreadable) {
  for (const char *text : {"", "not json", "[]", "{}", R"({"version":"1","slots":[]})", R"({"version":0,"slots":[]})",
                           R"({"version":1})", R"({"version":1,"slots":{}})"}) {
    SCOPED_TRACE(text);
    const SlotFile file = parse_file(text, std::strlen(text), 4);
    EXPECT_EQ(file.status, SlotFile::Status::UNREADABLE);
    EXPECT_EQ(file.slots.size(), 4u);
  }
  const std::string huge(FILE_MAX + 1, ' ');
  EXPECT_EQ(parse_file(huge.data(), huge.size(), 4).status, SlotFile::Status::UNREADABLE);
}

// Running out of memory says nothing about the file, so it is no reason to set it aside.
TEST(SlotFileFormat, OnlyAFileThatParsedBadlyIsUnreadable) {
  EXPECT_EQ(parse_failure_status(DeserializationError::NoMemory), SlotFile::Status::FAILED);
  for (auto code : {DeserializationError::EmptyInput, DeserializationError::IncompleteInput,
                    DeserializationError::InvalidInput, DeserializationError::TooDeep}) {
    SCOPED_TRACE(DeserializationError(code).c_str());
    EXPECT_EQ(parse_failure_status(code), SlotFile::Status::UNREADABLE);
  }
}

TEST(SlotFileFormat, ANewerVersionIsNewer) {
  const char *text = R"({"version":2,"slots":[{"slot":1,"enabled":true,"name":"A","topic":"t","kind":"sensor"}]})";
  const SlotFile file = parse_file(text, std::strlen(text), 4);
  EXPECT_EQ(file.status, SlotFile::Status::NEWER);
  EXPECT_TRUE(file.slots[0].empty());
}

TEST(SlotFileFormat, BadEntriesGoAndTheRestStays) {
  const char *text = R"({"version":1,"slots":[
      {"slot":9,"enabled":true,"name":"Past the end","topic":"a","kind":"sensor"},
      {"slot":0,"enabled":true,"name":"Before the start","topic":"a","kind":"sensor"},
      "not an object",
      {"enabled":true,"name":"No number","topic":"a","kind":"sensor"},
      {"slot":2,"enabled":"yes","name":"Wrong type","topic":"a","kind":"sensor"},
      {"slot":3,"enabled":true,"name":"First","topic":"a","kind":"sensor"},
      {"slot":3,"enabled":true,"name":"Second","topic":"b","kind":"sensor"},
      {"slot":4,"enabled":true,"name":"","topic":"a+b","kind":"sensor"}]})";
  LogCapture::instance().clear();
  const SlotFile file = parse_file(text, std::strlen(text), 4);
  ASSERT_EQ(file.status, SlotFile::Status::OK);
  EXPECT_TRUE(file.slots[0].empty());
  EXPECT_TRUE(file.slots[1].empty());
  EXPECT_EQ(file.slots[2].name, "First");
  // Kept as written: validation at boot keeps it from running and says why.
  EXPECT_EQ(file.slots[3].topic, "a+b");
  // The log is the only trace of why a slot went: a line for each entry dropped.
  EXPECT_EQ(LogCapture::instance().count("Slot 9 is past the 4 this firmware has"), 1u);
  EXPECT_EQ(LogCapture::instance().count("Slot 0 is past the 4 this firmware has"), 1u);
  EXPECT_EQ(LogCapture::instance().count("A slot entry without a slot number was dropped"), 2u);
  EXPECT_EQ(LogCapture::instance().count("Slot 2 was dropped: 'enabled' must be true or false"), 1u);
  EXPECT_EQ(LogCapture::instance().count("Slot 3 is listed twice; the first entry stands"), 1u);
  EXPECT_EQ(LogCapture::instance().count("more slot entries were dropped"), 0u);
}

// An entry with a string past what a save takes goes, with a line in the log, before the string is
// copied: a file written by hand could hold one as long as itself. A string at its limit stays.
TEST(SlotFileFormat, AnEntryWithAStringPastItsLimitGoes) {
  struct Case {
    const char *key;
    size_t max;
    const char *kind;
  };
  for (const Case &c : {Case{"name", SLOT_NAME_MAX, "sensor"}, Case{"topic", TOPIC_MAX, "sensor"},
                        Case{"json_path", JSON_PATH_MAX, "sensor"}, Case{"unit", UNIT_MAX, "sensor"},
                        Case{"payload_on", PAYLOAD_STATE_MAX, "binary_sensor"},
                        Case{"payload_off", PAYLOAD_STATE_MAX, "binary_sensor"}}) {
    SCOPED_TRACE(c.key);
    const std::string key = c.key;
    std::string fields = R"("enabled":true,"kind":")" + std::string(c.kind) + "\"";
    if (key != "name")
      fields += R"(,"name":"N")";
    if (key != "topic")
      fields += R"(,"topic":"t")";
    const auto entry = [&](int slot, size_t length) {
      return R"({"slot":)" + std::to_string(slot) + "," + fields + ",\"" + key + "\":\"" + std::string(length, 'x') +
             "\"}";
    };
    const std::string text =
        R"({"version":1,"slots":[)" + entry(1, c.max) + "," + entry(2, c.max + 1) + "," + entry(3, 12000) + "]}";
    LogCapture::instance().clear();
    const SlotFile file = parse_file(text.c_str(), text.size(), 4);
    ASSERT_EQ(file.status, SlotFile::Status::OK);
    EXPECT_FALSE(file.slots[0].empty());
    EXPECT_TRUE(file.slots[1].empty());
    EXPECT_TRUE(file.slots[2].empty());
    const std::string why = "was dropped: '" + key + "' is over " + std::to_string(c.max) + " bytes";
    EXPECT_EQ(LogCapture::instance().count(("Slot 2 " + why).c_str()), 1u);
    EXPECT_EQ(LogCapture::instance().count(("Slot 3 " + why).c_str()), 1u);
  }
}

// The limits are a save's: a name is judged trimmed, and a field the slot's kind does not keep is
// neither judged nor read, wherever the kind stands, as a save would clear it.
TEST(SlotFileFormat, AFileIsHeldToTheLimitsASaveTakes) {
  const std::string padded = "   " + std::string(SLOT_NAME_MAX, 'n') + "   ";
  const std::string text =
      std::string(R"({"version":1,"slots":[)") + R"({"slot":1,"enabled":true,"name":")" + padded +
      R"(","topic":"t","kind":"sensor"},)" + R"({"slot":2,"enabled":true,"name":"T","topic":"t","unit":")" +
      std::string(6000, 'u') + R"(","kind":"text_sensor"},)" +
      R"({"slot":3,"enabled":true,"name":"S","topic":"t","payload_on":")" + std::string(6000, 'p') +
      R"(","kind":"sensor"},)" + R"({"slot":4,"enabled":true,"name":"B","topic":"t","kind":"binary_sensor","unit":")" +
      std::string(40, 'u') + R"("}]})";
  LogCapture::instance().clear();
  const SlotFile file = parse_file(text.c_str(), text.size(), 4);
  ASSERT_EQ(file.status, SlotFile::Status::OK);
  EXPECT_EQ(file.slots[0].name, std::string(SLOT_NAME_MAX, 'n'));
  EXPECT_EQ(file.slots[1].unit, "");
  EXPECT_EQ(file.slots[2].payload_on, "ON");
  EXPECT_EQ(file.slots[3].unit, "");
  EXPECT_EQ(LogCapture::instance().count("was dropped"), 0u);
}

// A hand-made file of a thousand bad entries logs a few of them and a count, not a line each:
// a thousand lines at boot would hold the loop on the logger past the watchdog.
TEST(SlotFileFormat, AFileOfManyBadEntriesLogsAFewAndACount) {
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 0; i < 1000; i++)
    text += i == 0 ? R"({"slot":99})" : R"(,{"slot":99})";
  text += "]}";
  ASSERT_LE(text.size(), FILE_MAX);
  LogCapture::instance().clear();
  const SlotFile file = parse_file(text.data(), text.size(), 4);
  EXPECT_EQ(file.status, SlotFile::Status::OK);
  EXPECT_EQ(LogCapture::instance().count("is past the"), DROPPED_LOGGED);
  EXPECT_EQ(LogCapture::instance().count("992 more slot entries were dropped"), 1u);
}

}  // namespace esphome::mqtt_subscriptions::testing
