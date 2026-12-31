#include "common.h"
#include <utime.h>
#include <cmath>

namespace esphome::mqtt_subscriptions::testing {

using Result = MqttSubscriptions::Result;

// get_name() is deprecated from ESPHome 2026.11 on.
static std::string name_of(const EntityBase *entity) {
  char buf[ENTITY_NAME_BUF_SIZE];
  return entity->get_name_to(buf).str();
}

static SlotConfig outdoor() {
  SlotConfig slot = slot_of("Outdoor temperature", "zigbee2mqtt/outdoor");
  slot.json_path = "temperature";
  slot.unit = "°C";
  slot.decimals = 2;
  return slot;
}

class ComponentTest : public SlotsTest {};

TEST_F(ComponentTest, SetsUpBetweenTheMountAndEntitySettings) {
  MqttSubscriptions subs;
  EXPECT_FLOAT_EQ(subs.get_setup_priority(), setup_priority::HARDWARE + 3.0f);
  EXPECT_GT(subs.get_setup_priority(), setup_priority::HARDWARE + 1.0f);   // entity settings apply
  EXPECT_LT(subs.get_setup_priority(), setup_priority::HARDWARE + 10.0f);  // the storage mounts
  EXPECT_EQ(global_mqtt_subscriptions, &subs);
}

// Slot N sorts at the weight + N - 1 in the group, so the page lists the slots in their order.
// Every other case boots with no server, which the hand-over must skip.
TEST_F(ComponentTest, EachRunningSlotSortsByItsNumberInTheGroup) {
  SlotConfig disabled = slot_of("Spare", "spare");
  disabled.enabled = false;
  this->plant({outdoor(), disabled, slot_of("Garage door", "z2m/garage", SlotKind::BINARY_SENSOR),
               slot_of("Weather", "weather/text", SlotKind::TEXT_SENSOR)});
  web_server::WebServer server;
  const uint64_t group = 0x4D515454u;
  TestSubscriptions &s =
      this->boot([&server, group](TestSubscriptions &s) { s.set_web_server_sorting(&server, group, 1.0f); });
  ASSERT_FALSE(s.active(1));
  EXPECT_EQ(server.sorting_entitys_.size(), 3u);
  for (size_t slot : {size_t{0}, size_t{2}, size_t{3}}) {
    SCOPED_TRACE(slot);
    ASSERT_TRUE(s.active(slot));
    const auto sorting = server.sorting_entitys_.find(s.entity(slot));
    ASSERT_NE(sorting, server.sorting_entitys_.end());
    EXPECT_FLOAT_EQ(sorting->second.weight, 1.0f + slot);
    EXPECT_EQ(sorting->second.group_id, group);
  }
}

TEST_F(ComponentTest, EachEnabledSlotIsAnEntityOfItsKind) {
  SlotConfig disabled = slot_of("Spare", "spare");
  disabled.enabled = false;
  this->plant({outdoor(), slot_of("Garage door", "z2m/garage", SlotKind::BINARY_SENSOR),
               slot_of("Weather", "weather/text", SlotKind::TEXT_SENSOR), disabled});
  const size_t sensors = App.get_sensors().size();
  const size_t binaries = App.get_binary_sensors().size();
  const size_t texts = App.get_text_sensors().size();
  TestSubscriptions &s = this->boot();

  ASSERT_EQ(App.get_sensors().size(), sensors + 1);
  ASSERT_EQ(App.get_binary_sensors().size(), binaries + 1);
  ASSERT_EQ(App.get_text_sensors().size(), texts + 1);
  sensor::Sensor *sensor = s.sensor(0);
  EXPECT_EQ(App.get_sensors()[sensors], sensor);
  EXPECT_EQ(name_of(sensor), "Outdoor temperature");
  EXPECT_EQ(sensor->get_object_id_hash(), fnv1_hash("outdoor_temperature"));
  EXPECT_EQ(sensor->get_unit_of_measurement_ref(), "°C");
  EXPECT_EQ(sensor->get_accuracy_decimals(), 2);
  EXPECT_EQ(sensor->get_state_class(), sensor::STATE_CLASS_MEASUREMENT);
  EXPECT_FALSE(sensor->is_internal());
  EXPECT_EQ(App.get_binary_sensors()[binaries], s.binary(1));
  EXPECT_EQ(name_of(s.binary(1)), "Garage door");
  EXPECT_EQ(App.get_text_sensors()[texts], s.text(2));
  EXPECT_EQ(name_of(s.text(2)), "Weather");
  EXPECT_FALSE(s.active(3));
  EXPECT_EQ(s.state(3), SlotState::OFF);
  EXPECT_FALSE(s.reboot_required());
}

TEST_F(ComponentTest, AUnitlessNumberHasNoUnit) {
  this->plant({slot_of("Count", "c")});
  TestSubscriptions &s = this->boot();
  EXPECT_EQ(s.sensor(0)->get_unit_of_measurement_ref(), "");
  EXPECT_EQ(s.sensor(0)->get_accuracy_decimals(), 1);
}

// The client hands a message to every subscription that matches, so a topic shared by two
// slots is subscribed once and read once.
TEST_F(ComponentTest, OneSubscriptionPerTopicAndOneMessageToEverySlotOnIt) {
  SlotConfig humidity = slot_of("Outdoor humidity", "zigbee2mqtt/outdoor");
  humidity.json_path = "humidity";
  humidity.unit = "%";
  this->plant({outdoor(), humidity, slot_of("Weather", "weather/text", SlotKind::TEXT_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->online();
  ASSERT_EQ(this->client->subscriptions().size(), 2u);
  EXPECT_EQ(this->subscriptions_to("zigbee2mqtt/outdoor"), 1u);
  EXPECT_EQ(this->subscriptions_to("weather/text"), 1u);
  for (const auto &sub : this->client->subscriptions())
    EXPECT_EQ(sub.qos, 0);

  this->deliver("zigbee2mqtt/outdoor", R"({"battery":97,"temperature":21.4,"humidity":48})");
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 21.4f);
  EXPECT_FLOAT_EQ(s.sensor(1)->state, 48.0f);
  EXPECT_FALSE(s.text(2)->has_state());
  this->deliver("weather/text", "Sunny");
  EXPECT_EQ(s.text(2)->state, "Sunny");
}

TEST_F(ComponentTest, SlotsThatDoNotRunAreNotSubscribed) {
  SlotConfig disabled = slot_of("Spare", "spare");
  disabled.enabled = false;
  SlotConfig invalid = slot_of("Bad", "bad/#");
  this->plant({disabled, invalid});
  TestSubscriptions &s = this->boot();
  this->online();
  EXPECT_TRUE(this->client->subscriptions().empty());
  EXPECT_TRUE(this->client->sent_subscribes.empty());
  EXPECT_EQ(this->get()["slots"][1]["status"]["error"],
            "invalid: 'topic' cannot contain '+' or '#': a slot takes one topic");
  EXPECT_EQ(s.state(1), SlotState::OFF);
}

// Every message is published, as upstream's mqtt_subscribe does, and errors are logged when
// they change.
TEST_F(ComponentTest, EveryMessageIsPublishedAndAnErrorLoggedOnce) {
  this->plant({slot_of("Outdoor", "t")});
  TestSubscriptions &s = this->boot();
  this->online();
  int published = 0;
  s.sensor(0)->add_on_state_callback([&published](float) { published++; });
  this->deliver("t", "20");
  this->deliver("t", "20");
  EXPECT_EQ(published, 2);
  LogCapture::instance().clear();
  this->deliver("t", "warm");
  this->deliver("t", "hot");
  EXPECT_EQ(published, 4);
  EXPECT_TRUE(std::isnan(s.sensor(0)->state));
  EXPECT_EQ(s.error(0), "not a number");
  EXPECT_EQ(LogCapture::instance().count("Slot 1 'Outdoor': not a number"), 1u);
  this->deliver("t", "21");
  EXPECT_EQ(s.error(0), "");
  EXPECT_EQ(LogCapture::instance().count("Slot 1 'Outdoor' reads again"), 1u);
}

TEST_F(ComponentTest, AClearedTopicIsUnknown) {
  this->plant(
      {slot_of("N", "n"), slot_of("B", "b", SlotKind::BINARY_SENSOR), slot_of("T", "t", SlotKind::TEXT_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->online();
  this->deliver("n", "5");
  this->deliver("b", "ON");
  this->deliver("t", "x");
  this->deliver("n", "");
  this->deliver("b", "");
  this->deliver("t", "");
  EXPECT_TRUE(std::isnan(s.sensor(0)->state));
  EXPECT_FALSE(s.binary(1)->has_state());
  EXPECT_EQ(s.text(2)->state, "");
  for (size_t i = 0; i < 3; i++)
    EXPECT_EQ(s.error(i), "");
}

// The client drops a message over max_payload_size before any slot hears of it: the value, the
// error, the last message and its age stay as they were, and only the log says why.
TEST_F(ComponentTest, AMessageOverTheClientsCapReachesNoSlot) {
  this->plant({slot_of("N", "n"), slot_of("T", "t", SlotKind::TEXT_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->online();
  this->deliver("n", "warm");
  this->deliver("t", "kept");
  ASSERT_EQ(s.error(0), "not a number");
  s.now += 5000;
  const std::string large = "{\"pad\":\"" + std::string(PAYLOAD_MAX, 'x') + "\"}";
  this->deliver("n", large);
  this->deliver("t", large);
  EXPECT_EQ(this->client->dropped_for_test, 2);
  EXPECT_TRUE(std::isnan(s.sensor(0)->state));
  EXPECT_EQ(s.error(0), "not a number");
  EXPECT_EQ(s.raw(0), "warm");
  EXPECT_EQ(s.text(1)->state, "kept");
  EXPECT_EQ(s.raw(1), "kept");
  EXPECT_EQ(this->get()["slots"][0]["status"]["age_s"], 5);
}

// A message whose copy the largest free block would not hold is as one not received: the value,
// the last message and its age stay, and the error says why until a message is read again.
TEST_F(ComponentTest, AMessageWithoutRoomForItsCopyLeavesTheSlotAsItWas) {
  this->plant(
      {slot_of("N", "n"), slot_of("T", "t", SlotKind::TEXT_SENSOR), slot_of("B", "b", SlotKind::BINARY_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->online();
  this->deliver("n", "21.5");
  this->deliver("t", "kept");
  this->deliver("b", "ON");
  s.now += 5000;
  s.heap.largest = 8;
  this->deliver("n", "     23.5");
  this->deliver("t", "replaced");
  this->deliver("b", "     OFF");
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 21.5f);
  EXPECT_EQ(s.error(0), NO_ROOM);
  EXPECT_EQ(s.raw(0), "21.5");
  EXPECT_EQ(s.text(1)->state, "kept");
  EXPECT_EQ(s.error(1), NO_ROOM);
  EXPECT_TRUE(s.binary(2)->state);
  EXPECT_EQ(s.error(2), NO_ROOM);
  EXPECT_EQ(this->get()["slots"][0]["status"]["age_s"], 5);
  s.heap.largest = SIZE_MAX;
  this->deliver("n", "     23.5");
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 23.5f);
  EXPECT_EQ(s.error(0), "");
}

// The start of a slot's last message is kept in a block of its own, taken before the message changes
// the slot: without one the message is as one not received, though its value takes no copy. The
// block then stays, and no later message takes another.
TEST_F(ComponentTest, AMessageWithoutRoomForItsStartLeavesTheSlotAsItWas) {
  SlotConfig slot = slot_of("N", "n");
  slot.json_path = "v";
  this->plant({slot});
  TestSubscriptions &s = this->boot();
  this->online();
  s.heap.largest = RAW_MAX;
  this->deliver("n", R"({"v":21.5})");
  EXPECT_FALSE(s.has_value(0));
  EXPECT_TRUE(std::isnan(s.sensor(0)->state));
  EXPECT_EQ(s.error(0), NO_ROOM);
  EXPECT_EQ(s.raw(0), "");

  s.heap.largest = RAW_MAX + 1;
  this->deliver("n", R"({"v":21.5})");
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 21.5f);
  EXPECT_EQ(s.error(0), "");
  EXPECT_EQ(s.raw(0), R"({"v":21.5})");

  const char *block = s.raw(0).data();
  s.heap.largest = 0;
  this->deliver("n", R"({"v":22.5,"pad":")" + std::string(100, 'x') + R"("})");
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 22.5f);
  EXPECT_EQ(s.raw(0).size(), RAW_MAX);
  EXPECT_EQ(s.raw(0).data(), block);
}

// A message of exactly the cap is read whole.
TEST_F(ComponentTest, AMessageAtTheCapIsRead) {
  this->plant({slot_of("N", "n")});
  TestSubscriptions &s = this->boot();
  this->online();
  const std::string at_cap = std::string(PAYLOAD_MAX - 4, ' ') + "21.5";
  this->deliver("n", at_cap);
  EXPECT_EQ(this->client->dropped_for_test, 0);
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 21.5f);
  EXPECT_EQ(s.error(0), "");
}

// A retained value is a level: plain callbacks (automation edges) skip it, full-state ones
// (bindings) get it. So is the first value after a message the slot could not read.
TEST_F(ComponentTest, AnOnOffSlotsFirstValueIsALevel) {
  this->plant({slot_of("Door", "d", SlotKind::BINARY_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->online();
  int plain = 0;
  int full = 0;
  s.binary(0)->add_on_state_callback([&plain](bool) { plain++; });
  s.binary(0)->add_full_state_callback([&full](optional<bool>, optional<bool>) { full++; });
  this->deliver("d", "ON");
  EXPECT_EQ(plain, 0);
  EXPECT_EQ(full, 1);
  this->deliver("d", "OFF");
  EXPECT_EQ(plain, 1);
  EXPECT_EQ(full, 2);
  this->deliver("d", "maybe");
  EXPECT_FALSE(s.binary(0)->has_state());
  EXPECT_EQ(s.error(0), "neither ON nor OFF");
  EXPECT_EQ(plain, 1);
  EXPECT_EQ(full, 3);  // the state going unknown
  // OFF, unknown, ON: a level again, not a press.
  this->deliver("d", "ON");
  EXPECT_TRUE(s.binary(0)->state);
  EXPECT_EQ(plain, 1);
  EXPECT_EQ(full, 4);
  this->deliver("d", "OFF");
  EXPECT_EQ(plain, 2);
}

TEST_F(ComponentTest, AFullEntityTableLeavesTheSlotOff) {
  static std::vector<sensor::Sensor *> fillers;
  this->plant({slot_of("Outdoor", "t"), slot_of("Door", "d", SlotKind::BINARY_SENSOR)});
  this->boot([](TestSubscriptions &) {
    while (App.get_sensors().size() < App.get_sensors().capacity()) {
      fillers.push_back(new sensor::Sensor());
      App.register_sensor(fillers.back(), "Filler", 0, 0);
    }
  });
  TestSubscriptions &s = *this->subs;
  this->online();
  EXPECT_FALSE(s.active(0));
  EXPECT_TRUE(s.active(1));
  EXPECT_EQ(this->get()["slots"][0]["status"]["error"], "no room in the entity table");
  EXPECT_EQ(this->subscriptions_to("t"), 0u);
  EXPECT_EQ(this->subscriptions_to("d"), 1u);
}

TEST_F(ComponentTest, TheSecondCrashInARowSuspendsTheSlots) {
  this->plant({slot_of("Outdoor", "t")});
  this->board.rtc = armed_streak(1);
  this->board.panic = true;
  TestSubscriptions &s = this->boot();
  EXPECT_TRUE(s.suspended());
  // The entity stays, so Home Assistant keeps the same set.
  EXPECT_TRUE(s.active(0));
  EXPECT_EQ(s.state(0), SlotState::SUSPENDED);
  EXPECT_EQ(this->get()["suspended"], true);
  // A restart is what retries them.
  EXPECT_TRUE(s.reboot_required());
  EXPECT_FALSE(this->get()["slots"][0]["pending"].as<bool>());
  EXPECT_EQ(this->get()["slots"][0]["status"]["state"], "suspended");
  // mqtt_config's own setup found the streak already evaluated, and MQTT still runs.
  EXPECT_EQ(this->config->crash_streak(), 2);
  EXPECT_EQ(this->board.rtc.armed, 0);
  // Nor does a connect subscribe them.
  this->online();
  EXPECT_TRUE(this->client->subscriptions().empty());
  EXPECT_TRUE(this->client->sent_subscribes.empty());
}

// The same streak with no slot running holds nothing back, so it asks for no restart.
TEST_F(ComponentTest, TheSecondCrashSuspendsNothingWithoutSlots) {
  this->board.rtc = armed_streak(1);
  this->board.panic = true;
  TestSubscriptions &s = this->boot();
  EXPECT_EQ(this->config->crash_streak(), 2);
  EXPECT_FALSE(s.suspended());
  EXPECT_FALSE(s.reboot_required());
  EXPECT_EQ(this->get()["suspended"], false);
}

TEST_F(ComponentTest, TheFirstCrashLeavesThemRunning) {
  this->plant({slot_of("Outdoor", "t")});
  this->board.rtc = armed_streak(0);
  this->board.panic = true;
  TestSubscriptions &s = this->boot();
  this->online();
  EXPECT_FALSE(s.suspended());
  EXPECT_EQ(this->subscriptions_to("t"), 1u);
}

// A longer streak suspends them as the second crash does, and a save that leaves no slot
// pending still asks for the restart that retries them.
TEST_F(ComponentTest, TheThirdCrashInARowKeepsThemSuspended) {
  this->plant({slot_of("Outdoor", "t")});
  this->board.rtc = armed_streak(2);
  this->board.panic = true;
  TestSubscriptions &s = this->boot();
  EXPECT_EQ(this->config->crash_streak(), 3);
  EXPECT_TRUE(s.suspended());
  EXPECT_EQ(s.state(0), SlotState::SUSPENDED);
  EXPECT_TRUE(this->client->subscriptions().empty());
  ASSERT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})").result, Result::OK);
  const Answer answer = this->post(R"({"slot":2,"action":"clear"})");
  EXPECT_EQ(answer.result, Result::OK);
  const JsonDocument doc = this->get();
  for (int i = 0; i < 4; i++)
    EXPECT_FALSE(doc["slots"][i]["pending"].as<bool>()) << i + 1;
  EXPECT_TRUE(answer.reboot_required);
}

// Subscribed once the client connects: a first enable later in the boot needs no reboot.
TEST_F(ComponentTest, SlotsWaitForTheBrokerAndThenRead) {
  this->plant({slot_of("Outdoor", "t")});
  TestSubscriptions &s = this->boot();
  EXPECT_EQ(s.state(0), SlotState::WAITING);
  this->online();
  EXPECT_EQ(s.state(0), SlotState::WAITING);  // no message yet
  this->deliver("t", "4");
  EXPECT_EQ(s.state(0), SlotState::OK);
  this->deliver("t", "x");
  EXPECT_EQ(s.state(0), SlotState::ERROR);
  this->client->drop_for_test(mqtt::MQTTClientDisconnectReason::TCP_DISCONNECTED);
  EXPECT_EQ(s.state(0), SlotState::WAITING);
}

// --- The file ---

TEST_F(ComponentTest, ASaveRewritesTheFileAndKeepsTheOtherSlots) {
  this->plant({outdoor()});
  this->boot();
  // A hand edit since boot, which the save has to keep.
  SlotConfig edited = outdoor();
  edited.decimals = 3;
  this->plant({edited});
  const Answer answer =
      this->post(R"({"slot":3,"enabled":true,"name":"Door","topic":"z2m/door","kind":"binary_sensor"})");
  EXPECT_EQ(answer.result, Result::OK);
  EXPECT_EQ(answer.message, "Saved; applies after a reboot");
  EXPECT_TRUE(answer.reboot_required);
  EXPECT_FALSE(exists(this->file() + ".tmp"));
  const std::string text = read_text(this->file());
  const SlotFile file = parse_file(text.data(), text.size(), 4);
  EXPECT_EQ(file.slots[0], edited);
  EXPECT_EQ(file.slots[2].name, "Door");
  EXPECT_EQ(file.slots[2].kind, SlotKind::BINARY_SENSOR);
}

TEST_F(ComponentTest, TheFirstSaveMakesTheFolder) {
  this->boot();
  ASSERT_FALSE(exists(this->folder()));
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::OK);
  EXPECT_TRUE(exists(this->file()));
}

TEST_F(ComponentTest, AFailedWriteChangesNothing) {
  this->plant({outdoor()});
  this->boot();
  const std::string before = read_text(this->file());
  mkdir((this->file() + ".tmp").c_str(), 0755);  // the write cannot open it
  const Answer answer = this->post(R"({"slot":2,"enabled":true,"name":"A","topic":"a","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::STORAGE);
  EXPECT_EQ(answer.message, "Storage unavailable");
  EXPECT_EQ(MqttSubscriptions::http_status(answer.result), 503);
  EXPECT_FALSE(answer.reboot_required);
  EXPECT_EQ(read_text(this->file()), before);
  EXPECT_TRUE(this->get()["slots"][1]["topic"] == "");
  rmdir((this->file() + ".tmp").c_str());
}

// The folder's name is taken, so no folder is made and the write cannot open its file under it.
// A folder that cannot be made is AStorageGoneFromUnderneathTakesNoSave.
TEST_F(ComponentTest, AFileWhereTheFolderGoesTakesNoSave) {
  this->boot();
  write_text(this->folder(), "a file where the folder goes");
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::STORAGE);
  EXPECT_EQ(LogCapture::instance().count(("Opening " + this->file() + ".tmp failed").c_str()), 1u);
  std::remove(this->folder().c_str());
}

// A folder where the file goes cannot be read, so nothing is concluded and nothing written.
TEST_F(ComponentTest, AFolderWhereTheFileGoesTakesNoSave) {
  this->boot();
  mkdir(this->folder().c_str(), 0755);
  mkdir(this->file().c_str(), 0755);
  write_text(this->file() + "/keep", "x");
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::STORAGE);
  EXPECT_FALSE(exists(this->file() + ".tmp"));
  EXPECT_FALSE(exists(this->file() + ".bad"));
}

// A full filesystem shows at the close: the old file stays, and the temporary goes.
TEST_F(ComponentTest, AWriteThatCannotFinishLeavesTheOldFile) {
  // Without it the link dangles and the open fails instead, which leaves the link behind.
  if (!exists("/dev/full"))
    GTEST_SKIP() << "no /dev/full";
  this->plant({outdoor()});
  this->boot();
  const std::string before = read_text(this->file());
  ASSERT_EQ(symlink("/dev/full", (this->file() + ".tmp").c_str()), 0);
  EXPECT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::STORAGE);
  EXPECT_EQ(read_text(this->file()), before);
  struct stat st;
  EXPECT_NE(lstat((this->file() + ".tmp").c_str(), &st), 0);
}

// A restored file's entry with a string past its limit is dropped as the file is read: the slot is
// empty, and a save writes the file without it.
TEST_F(ComponentTest, AnEntryDroppedForALongStringGoesAtTheNextSave) {
  const std::string long_name(FILE_MAX / 2, 'n');
  this->plant_text(R"({"version":1,"slots":[{"slot":1,"enabled":true,"name":")" + long_name +
                   R"(","topic":"a","kind":"sensor"},{"slot":3,"topic":"c"}]})");
  TestSubscriptions &s = this->boot();
  EXPECT_FALSE(s.active(0));
  EXPECT_EQ(this->get()["slots"][0]["topic"].as<std::string>(), "");
  ASSERT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})").result, Result::OK);
  const std::string text = read_text(this->file());
  EXPECT_EQ(text.find(long_name), std::string::npos);
  EXPECT_NE(text.find(R"("topic":"b")"), std::string::npos);
  EXPECT_NE(text.find(R"("topic":"c")"), std::string::npos);
}

// Written back in full, a restored file that left fields out grows: every field comes back, and a
// string held as \u0000 escapes stays six bytes a character. Past what a read takes, the save fails
// and the file stays as it was.
TEST_F(ComponentTest, ASaveThatWouldOutgrowTheFileIsRefused) {
  std::string nuls;
  for (size_t i = 0; i < TOPIC_MAX; i++)
    nuls += "\\u0000";
  std::string restored = R"({"version":1,"slots":[)";
  for (int i = 1; i <= MAX_SLOTS; i++)
    restored += (i > 1 ? "," : "") + std::string(R"({"slot":)") + std::to_string(i) + R"(,"name":")" +
                nuls.substr(0, 6 * SLOT_NAME_MAX) + R"(","topic":")" + nuls + R"("})";
  restored += "]}";
  ASSERT_LE(restored.size(), FILE_MAX);
  this->plant_text(restored);
  this->boot([](TestSubscriptions &s) { s.set_max_slots(MAX_SLOTS); });
  ASSERT_TRUE(this->get()["file_error"].isNull());
  const Answer answer = this->post(R"({"slot":1,"enabled":true,"name":"B","topic":"b","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::STORAGE);
  EXPECT_EQ(answer.message, "Storage unavailable");
  EXPECT_EQ(read_text(this->file()), restored);
  EXPECT_FALSE(exists(this->file() + ".tmp"));
  EXPECT_EQ(LogCapture::instance().count("over the 16384 bytes a read takes; not written"), 1u);
}

TEST_F(ComponentTest, ASaveThatRanOutOfMemoryKeepsTheOldFile) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  const std::string before = read_text(this->file());
  s.fail_serialize = true;
  const Answer answer = this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::STORAGE);
  EXPECT_EQ(read_text(this->file()), before);
  EXPECT_FALSE(exists(this->file() + ".tmp"));
  EXPECT_EQ(LogCapture::instance().count("Out of memory building"), 1u);
}

// Over the 16 KiB a save could write: broken, so set aside at boot.
TEST_F(ComponentTest, AnOversizedFileIsSetAside) {
  this->plant_text("{\"version\":1,\"slots\":[]}" + std::string(FILE_MAX, ' '));
  TestSubscriptions &s = this->boot();
  EXPECT_FALSE(s.active(0));
  EXPECT_FALSE(exists(this->file()));
  EXPECT_TRUE(exists(this->file() + ".bad"));
}

// The folder cannot be made: the one it goes in is gone.
TEST_F(ComponentTest, AStorageGoneFromUnderneathTakesNoSave) {
  this->boot();
  remove_tree(this->storage.get_base_path());
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::STORAGE);
  EXPECT_EQ(LogCapture::instance().count(("Creating " + this->folder() + " failed").c_str()), 1u);
}

TEST_F(ComponentTest, AnUnmountedStorageRunsNothingAndTakesNoSave) {
  static dir_storage::DirStorage unmounted;  // never set up
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) {
    s.set_storage(&unmounted);
    s.set_check_interval(10);
  });
  EXPECT_FALSE(s.active(0));
  // Nothing to look at, so the check looks at nothing.
  const size_t looks = s.looks;
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_EQ(s.looks, looks);
  EXPECT_FALSE(s.reboot_required());
  const Answer answer = this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::STORAGE);
  EXPECT_EQ(answer.message, "Storage unavailable");
  EXPECT_EQ(this->get()["file_error"], "unavailable");
  // The same check over a mounted storage looks, and finds the slot the next boot would run: the
  // pass above did run.
  s.set_storage(&this->storage);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_GT(s.looks, looks);
  EXPECT_TRUE(s.reboot_required());
}

TEST_F(ComponentTest, AnUnreadableFileIsSetAsideAtBoot) {
  this->plant_text("{\"version\":1,\"slots\":[");
  TestSubscriptions &s = this->boot();
  EXPECT_FALSE(exists(this->file()));
  EXPECT_EQ(read_text(this->file() + ".bad"), "{\"version\":1,\"slots\":[");
  EXPECT_FALSE(s.active(0));
  EXPECT_EQ(this->get()["file_error"], "unreadable: renamed to subscriptions.json.bad");
  EXPECT_FALSE(this->get()["reboot_required"].as<bool>());
  // A save starts the file afresh and the notice goes.
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::OK);
  EXPECT_TRUE(this->get()["file_error"].isNull());
}

TEST_F(ComponentTest, AnUnreadableFileThatCannotBeMovedStaysAndRunsNothing) {
  this->plant_text("garbage");
  mkdir((this->file() + ".bad").c_str(), 0755);
  write_text(this->file() + ".bad/keep", "x");
  TestSubscriptions &s = this->boot();
  EXPECT_FALSE(s.active(0));
  EXPECT_EQ(read_text(this->file()), "garbage");
  EXPECT_EQ(LogCapture::instance().count("could not be read, nor renamed"), 1u);
  EXPECT_EQ(this->get()["file_error"], "unreadable");
  // A save would write over the bytes the rename is there to keep: it is refused, as a clear is.
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::STORAGE);
  EXPECT_EQ(this->post(R"({"slot":1,"action":"clear"})").result, Result::STORAGE);
  EXPECT_EQ(read_text(this->file()), "garbage");
  EXPECT_EQ(this->get()["file_error"], "unreadable");
}

// A file that breaks while a slot runs, found first by a save that cannot set it aside: the save
// is refused, and the list says what the next boot runs, which is none, with a restart due.
TEST_F(ComponentTest, ASaveThatFindsTheFileBrokenShowsWhatTheNextBootRuns) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  ASSERT_TRUE(s.active(0));
  this->plant_text("garbage");  // no look has seen it yet
  mkdir((this->file() + ".bad").c_str(), 0755);
  write_text(this->file() + ".bad/keep", "x");
  EXPECT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})").result, Result::STORAGE);
  const JsonDocument doc = this->get();
  EXPECT_EQ(doc["file_error"], "unreadable");
  EXPECT_EQ(doc["slots"][0]["topic"], "");
  EXPECT_TRUE(doc["slots"][0]["pending"].as<bool>());
  EXPECT_TRUE(doc["reboot_required"].as<bool>());
  EXPECT_EQ(read_text(this->file()), "garbage");
}

// A GET looks at the file as the periodic check does: it reads it again only once it changed.
// Reading and parsing it at every GET is what ran a board out of memory under a stalled broker.
TEST_F(ComponentTest, AGetReadsTheFileOnlyOnceItChanged) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  const size_t at_boot = s.reads;
  this->get();
  this->get();
  EXPECT_EQ(s.reads, at_boot);
  SlotConfig moved = outdoor();
  moved.topic = "zigbee2mqtt/outdoor/longer";
  this->plant({moved});
  EXPECT_TRUE(this->get()["slots"][0]["pending"].as<bool>());
  EXPECT_EQ(s.reads, at_boot + 1);
}

// Too little internal RAM to read the file: the read is put off as after a short read, the
// slots stay as last read, and the next look with room reads it.
TEST_F(ComponentTest, AReadThatWouldRunShortOfMemoryIsPutOff) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  SlotConfig moved = outdoor();
  moved.topic = "zigbee2mqtt/outdoor/longer";
  this->plant({moved});
  s.heap.free = 16 * 1024;  // the floor alone: nothing left for the read
  const size_t before = s.reads;
  JsonDocument doc = this->get();
  EXPECT_EQ(s.reads, before);
  EXPECT_EQ(doc["file_error"], "unavailable");
  EXPECT_FALSE(doc["slots"][0]["pending"].as<bool>());
  EXPECT_EQ(LogCapture::instance().count("not read now: too little memory"), 1u);

  s.heap = {};
  doc = this->get();
  EXPECT_TRUE(doc["file_error"].isNull());
  EXPECT_TRUE(doc["slots"][0]["pending"].as<bool>());
}

// The largest free block counts as well as the total: the text is read into one block, and the
// slots' vector is made beside it. One slot, so the text is the larger of the two.
TEST_F(ComponentTest, AReadNeedsOneBlockAsLargeAsTheFile) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.set_max_slots(1); });
  SlotConfig moved = outdoor();
  moved.topic = "zigbee2mqtt/outdoor/" + std::string(100, 'x');
  this->plant({moved});
  struct stat st;
  ASSERT_EQ(stat(this->file().c_str(), &st), 0);
  ASSERT_GT(static_cast<size_t>(st.st_size), s.slots_block_());
  const size_t both = static_cast<size_t>(st.st_size) + 1 + s.slots_block_() + 2 * s.BLOCK_OVERHEAD;
  s.heap.largest = both - 1;
  EXPECT_EQ(this->get()["file_error"], "unavailable");
  s.heap.largest = both;
  EXPECT_TRUE(this->get()["file_error"].isNull());
}

// A save reads the file first; with too little memory for that it says so, not "storage".
TEST_F(ComponentTest, ASaveShortOfMemoryAsksToTryAgain) {
  TestSubscriptions &s = this->boot();
  ASSERT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::OK);
  s.heap.free = 16 * 1024;
  const Answer answer = this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::LOW_MEMORY);
  EXPECT_EQ(answer.message, "Device is low on memory; try again");
  EXPECT_EQ(MqttSubscriptions::http_status(answer.result), 503);
  // The file is the one the first save wrote; the next look with room reads it all the same.
  s.heap = {};
  EXPECT_TRUE(this->get()["file_error"].isNull());
}

// A file that is not there, or is over the limit, has no text to read, but the slots' vector is
// made all the same: without room for it neither is taken as looked at, at boot or later.
TEST_F(ComponentTest, AFileWithNoTextToReadWantsRoomForTheSlotsVector) {
  for (const bool oversized : {false, true}) {
    SCOPED_TRACE(oversized);
    if (oversized)
      this->plant_text(std::string(FILE_MAX + 1, ' '));
    const auto short_of_it = [](TestSubscriptions &s) {
      s.heap.largest = s.slots_block_() + 2 * s.BLOCK_OVERHEAD;  // a byte short of an empty text
    };
    LogCapture::instance().clear();
    TestSubscriptions &s = this->boot(short_of_it);
    EXPECT_EQ(s.file_status(), SlotFile::Status::FAILED);
    EXPECT_EQ(LogCapture::instance().count("not read now: too little memory"), 1u);
    EXPECT_EQ(exists(this->file()), oversized);
    EXPECT_FALSE(exists(this->file() + ".bad"));
    const std::string body = R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor"})";
    const Answer answer = this->post(body);
    EXPECT_EQ(answer.result, Result::LOW_MEMORY);
    EXPECT_EQ(answer.message, "Device is low on memory; try again");
    EXPECT_EQ(s.file_status(), SlotFile::Status::FAILED);
    EXPECT_EQ(this->get()["file_error"], "unavailable");
    EXPECT_FALSE(exists(this->file() + ".bad"));

    // The next look with room settles what the file is.
    s.heap.largest++;
    const JsonDocument doc = this->get();
    if (oversized) {
      EXPECT_EQ(doc["file_error"], "unreadable");
    } else {
      EXPECT_TRUE(doc["file_error"].isNull());
    }
    s.heap = {};
    EXPECT_EQ(this->post(body).result, Result::OK);
    EXPECT_EQ(exists(this->file() + ".bad"), oversized);
    std::remove(this->file().c_str());
  }
}

// The read fits but the write would not: the copy, the document and the text come on top.
TEST_F(ComponentTest, ASaveWhoseWriteWouldRunShortOfMemoryIsPutOff) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  const std::string before = read_text(this->file());
  s.heap.free = 16 * 1024 + 4 * 1024;  // the floor and enough to read this file, not to write it
  const Answer answer = this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::LOW_MEMORY);
  EXPECT_EQ(answer.message, "Device is low on memory; try again");
  EXPECT_EQ(read_text(this->file()), before);
  EXPECT_EQ(LogCapture::instance().count("not saved now: too little memory"), 1u);
  s.heap = {};
  EXPECT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})").result, Result::OK);
}

// The text, built in one block of its own size, has to fit in one piece.
TEST_F(ComponentTest, ASaveNeedsOneBlockForTheWholeText) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  s.heap.largest = 2 * 1024;
  EXPECT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})").result,
            Result::LOW_MEMORY);
}

// The document is built between the write's room check and the text's block, and without PSRAM it can
// come out of that very block: the heap is looked at again right before the text.
TEST_F(ComponentTest, ASaveLooksForTheTextsBlockOnceTheDocumentIsBuilt) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  const std::string before = read_text(this->file());
  size_t looks = 0;
  s.on_heap = [&s, &looks]() {
    if (++looks == 3)  // after the read's check and the write's
      s.heap.largest = 256;
  };
  const std::string body = R"({"slot":2,"enabled":true,"name":"B","topic":"b","kind":"sensor"})";
  EXPECT_EQ(this->post(body).result, Result::STORAGE);
  s.on_heap = nullptr;
  EXPECT_EQ(looks, 3u);
  EXPECT_EQ(LogCapture::instance().count("Out of memory building"), 1u);
  EXPECT_EQ(read_text(this->file()), before);
  s.heap = {};
  EXPECT_EQ(this->post(body).result, Result::OK);
}

// Room for an answer: 16 KiB left over beyond its own 8 KiB, and its document where PSRAM does
// not take it (4 KiB and 1.5 KiB a slot, 4 slots here).
TEST_F(ComponentTest, RoomToAnswerKeepsTheFloor) {
  TestSubscriptions &s = this->boot();
  s.heap.psram_free = s.heap.psram_largest = 4 * 1024 * 1024;
  s.heap.free = 24 * 1024;
  EXPECT_TRUE(s.room_to_answer());
  s.heap.free = 24 * 1024 - 1;
  EXPECT_FALSE(s.room_to_answer());
  s.heap.psram_free = s.heap.psram_largest = 0;
  s.heap.free = 34 * 1024;
  EXPECT_TRUE(s.room_to_answer());
  s.heap.free = 34 * 1024 - 1;
  EXPECT_FALSE(s.room_to_answer());
}

// A file's text can hold one string as long as itself, which takes a PSRAM block of its own size,
// and twice that while the parser builds it: without one the read counts the document in internal
// RAM.
TEST_F(ComponentTest, AReadWantsAPsramBlockForTheLongestString) {
  TestSubscriptions &s = this->boot();
  const size_t size = 10000;
  s.heap.psram_free = 4 * 1024 * 1024;
  s.heap.psram_largest = 32 * 1024;
  s.heap.free = 16 * 1024 + s.read_need_(size, true);
  EXPECT_TRUE(s.room_to_read_(size));
  s.heap.psram_largest = 16 * 1024;  // the string's own size, short of what the parser grows it to
  EXPECT_FALSE(s.room_to_read_(size));
}

// std::vector aborts where no block holds every slot, however short the file and however much
// is free in pieces; the text is held beside it, so one block has to take both when no other
// takes either.
TEST_F(ComponentTest, AReadAndASaveWantABlockForTheSlotsVector) {
  TestSubscriptions &s = this->boot();
  const size_t size = 40;
  const size_t read = size + 1 + s.slots_block_() + 2 * s.BLOCK_OVERHEAD;
  const size_t write = s.write_text_(size) + s.slots_block_() + 2 * s.BLOCK_OVERHEAD;
  s.heap.largest = read;
  EXPECT_TRUE(s.room_to_read_(size));
  s.heap.largest = read - 1;
  EXPECT_FALSE(s.room_to_read_(size));
  s.heap.largest = write;
  EXPECT_TRUE(s.room_to_write_(size));
  s.heap.largest = write - 1;
  EXPECT_FALSE(s.room_to_write_(size));
}

// A nearly full PSRAM takes no document: the allocator would fall back to internal RAM, so the
// document counts there. Its 10 KiB here needs 16 KiB of PSRAM beside it, and a 4 KiB block.
TEST_F(ComponentTest, ANearlyFullPsramCountsAsNone) {
  TestSubscriptions &s = this->boot();
  s.heap.free = 24 * 1024;
  s.heap.psram_largest = 4 * 1024 * 1024;
  s.heap.psram_free = 26 * 1024;
  EXPECT_TRUE(s.room_to_answer());
  s.heap.psram_free = 26 * 1024 - 1;
  EXPECT_FALSE(s.room_to_answer());
  s.heap.psram_free = 4 * 1024 * 1024;
  s.heap.psram_largest = 4 * 1024 - 1;
  EXPECT_FALSE(s.room_to_answer());
}

// A read that fails now is not a broken file: nothing is set aside or overwritten.
TEST_F(ComponentTest, AFileThatCannotBeReadAtBootIsLeftAsItIs) {
  this->plant({outdoor()});
  const std::string before = read_text(this->file());
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.fail_reads = true; });
  EXPECT_FALSE(s.active(0));
  EXPECT_EQ(read_text(this->file()), before);
  EXPECT_FALSE(exists(this->file() + ".bad"));
  EXPECT_EQ(LogCapture::instance().count("no slot runs this boot"), 1u);
  EXPECT_EQ(this->get()["file_error"], "unavailable");
  // Once it reads again, the next boot would run the slot.
  s.fail_reads = false;
  JsonDocument doc = this->get();
  EXPECT_TRUE(doc["file_error"].isNull());
  EXPECT_TRUE(doc["reboot_required"].as<bool>());
}

TEST_F(ComponentTest, ASaveWhileTheFileCannotBeReadChangesNothing) {
  SlotConfig door = slot_of("Door", "d", SlotKind::BINARY_SENSOR);
  this->plant({outdoor(), door});
  TestSubscriptions &s = this->boot();
  const std::string before = read_text(this->file());
  s.fail_reads = true;
  const Answer answer = this->post(R"({"slot":3,"enabled":true,"name":"A","topic":"a","kind":"sensor"})");
  EXPECT_EQ(answer.result, Result::STORAGE);
  EXPECT_EQ(answer.message, "Storage unavailable");
  EXPECT_FALSE(answer.reboot_required);
  EXPECT_EQ(read_text(this->file()), before);
  EXPECT_FALSE(exists(this->file() + ".bad"));
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["file_error"], "unavailable");
  EXPECT_EQ(doc["slots"][1]["name"], "Door");  // what was read before stands
  s.fail_reads = false;
  EXPECT_EQ(this->post(R"({"slot":3,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::OK);
  const std::string text = read_text(this->file());
  EXPECT_EQ(parse_file(text.data(), text.size(), 4).slots[1], door);
}

TEST_F(ComponentTest, AStatThatFailsAtBootIsNoVerdictEither) {
  this->plant({outdoor()});
  const std::string before = read_text(this->file());
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.fail_stat = true; });
  EXPECT_FALSE(s.active(0));
  EXPECT_EQ(this->post(R"({"slot":2,"action":"clear"})").result, Result::STORAGE);
  EXPECT_EQ(read_text(this->file()), before);
  EXPECT_FALSE(exists(this->file() + ".bad"));
}

// Taken for a missing file, it would empty what the next boot runs and ask for a reboot.
TEST_F(ComponentTest, AStatThatFailsWhileSlotsRunIsNoVerdictEither) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.set_check_interval(10); });
  ASSERT_TRUE(s.active(0));
  ASSERT_EQ(s.file_status(), SlotFile::Status::OK);
  s.fail_stat = true;
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_EQ(s.file_status(), SlotFile::Status::FAILED);
  EXPECT_FALSE(s.reboot_required());
  EXPECT_TRUE(s.active(0));
  // The file is unchanged, but the last look failed: the next one reads it again.
  s.fail_stat = false;
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_EQ(s.file_status(), SlotFile::Status::OK);
  EXPECT_TRUE(this->get()["file_error"].isNull());
}

// What was last seen of the file stays as it was, so the next look tries again.
TEST_F(ComponentTest, TheCheckTriesAgainAfterAReadThatFailed) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.set_check_interval(10); });
  SlotConfig moved = outdoor();
  moved.topic = "zigbee2mqtt/outdoor_sensor";
  this->plant({moved});
  s.fail_reads = true;
  const size_t reads = s.reads;
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_GT(s.reads, reads);  // the pass tried, and the read failed
  EXPECT_FALSE(s.reboot_required());
  s.fail_reads = false;
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_TRUE(s.reboot_required());
}

// Rewritten into garbage while running: reported, and set aside only by the save that replaces it.
TEST_F(ComponentTest, AFileBrokenWhileRunningIsReportedAndSetAsideByTheNextSave) {
  this->plant({outdoor()});
  this->boot();
  this->plant_text("garbage");
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["file_error"], "unreadable");
  EXPECT_TRUE(doc["reboot_required"].as<bool>());  // the next boot would run nothing
  EXPECT_TRUE(exists(this->file()));
  EXPECT_EQ(this->post(R"({"slot":2,"enabled":true,"name":"A","topic":"a","kind":"sensor"})").result, Result::OK);
  EXPECT_EQ(read_text(this->file() + ".bad"), "garbage");
}

TEST_F(ComponentTest, NewerFirmwaresFileIsLeftAsItIs) {
  const std::string newer =
      R"({"version":2,"slots":[{"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor","qos":1}]})";
  this->plant_text(newer);
  TestSubscriptions &s = this->boot();
  this->online();
  EXPECT_FALSE(s.active(0));
  EXPECT_TRUE(this->client->subscriptions().empty());
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["file_error"], "newer_firmware");
  EXPECT_FALSE(doc["reboot_required"].as<bool>());
  for (const char *body :
       {R"({"slot":1,"enabled":true,"name":"B","topic":"b","kind":"sensor"})", R"({"slot":1,"action":"clear"})"}) {
    const Answer answer = this->post(body);
    EXPECT_EQ(answer.result, Result::NEWER_FILE);
    EXPECT_EQ(answer.message, "The subscriptions file was written by newer firmware; it is left as it is");
    EXPECT_EQ(MqttSubscriptions::http_status(answer.result), 503);
  }
  EXPECT_EQ(read_text(this->file()), newer);
  LogCapture::instance().clear();
  s.dump_config();
  EXPECT_EQ(LogCapture::instance().count("The file is newer firmware's; nothing runs"), 1u);
}

// Restored from newer firmware while slots run: they go on until the reboot, which runs none.
TEST_F(ComponentTest, ANewerFileAppearingWhileSlotsRunLeavesThemRunningUntilTheReboot) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  this->online();
  const std::string newer =
      R"({"version":2,"slots":[{"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor","qos":1}]})";
  this->plant_text(newer);
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["file_error"], "newer_firmware");
  EXPECT_TRUE(doc["reboot_required"].as<bool>());
  EXPECT_EQ(doc["slots"][0]["topic"], "");
  EXPECT_TRUE(doc["slots"][0]["pending"].as<bool>());
  EXPECT_EQ(doc["slots"][0]["entity"]["name"], "Outdoor temperature");
  EXPECT_TRUE(s.active(0));
  EXPECT_EQ(this->subscriptions_to("zigbee2mqtt/outdoor"), 1u);
  this->deliver("zigbee2mqtt/outdoor", R"({"temperature":21.5})");
  EXPECT_FLOAT_EQ(s.sensor(0)->state, 21.5f);
  EXPECT_EQ(this->post(R"({"slot":2,"action":"clear"})").result, Result::NEWER_FILE);
  EXPECT_EQ(read_text(this->file()), newer);

  TestSubscriptions &next = this->reboot();
  EXPECT_FALSE(next.active(0));
  EXPECT_FALSE(next.reboot_required());
}

// Deleted while slots run: the same, as the next boot would run none.
TEST_F(ComponentTest, AFileDeletedWhileSlotsRunLeavesThemRunningUntilTheReboot) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  ASSERT_EQ(std::remove(this->file().c_str()), 0);
  JsonDocument doc = this->get();
  EXPECT_TRUE(doc["file_error"].isNull());
  EXPECT_TRUE(doc["reboot_required"].as<bool>());
  EXPECT_EQ(doc["slots"][0]["topic"], "");
  EXPECT_TRUE(doc["slots"][0]["pending"].as<bool>());
  EXPECT_FALSE(doc["slots"][0]["entity"].isNull());
  EXPECT_TRUE(s.active(0));
  EXPECT_FALSE(this->reboot().active(0));
}

// --- Saves, clears and what waits for a reboot ---

TEST_F(ComponentTest, WhatASaveSaysAndWhatWaits) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  const char *same =
      R"({"slot":1,"enabled":true,"name":"Outdoor temperature","topic":"zigbee2mqtt/outdoor","kind":"sensor",)"
      R"("json_path":"temperature","unit":"°C","decimals":2})";
  const char *changed =
      R"({"slot":1,"enabled":true,"name":"Outdoor temperature","topic":"zigbee2mqtt/outdoor","kind":"sensor",)"
      R"("json_path":"temperature","unit":"°C","decimals":1})";
  EXPECT_EQ(this->post(same).message, "Nothing changed");
  Answer answer = this->post(changed);
  EXPECT_EQ(answer.message, "Saved; applies after a reboot");
  EXPECT_TRUE(answer.reboot_required);
  EXPECT_TRUE(s.reboot_required());
  EXPECT_TRUE(this->get()["slots"][0]["pending"].as<bool>());
  EXPECT_FALSE(this->get()["slots"][1]["pending"].as<bool>());
  // Back to what runs.
  answer = this->post(same);
  EXPECT_EQ(answer.message, "Saved");
  EXPECT_FALSE(answer.reboot_required);
  EXPECT_FALSE(this->get()["slots"][0]["pending"].as<bool>());
}

TEST_F(ComponentTest, WhatAClearSays) {
  SlotConfig disabled = slot_of("Spare", "spare");
  disabled.enabled = false;
  this->plant({outdoor(), disabled});
  this->boot();
  Answer answer = this->post(R"({"slot":1,"action":"clear"})");
  EXPECT_EQ(answer.message, "Cleared; its entity goes after a reboot");
  EXPECT_TRUE(answer.reboot_required);
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["slots"][0]["topic"], "");
  EXPECT_FALSE(doc["slots"][0]["entity"].isNull());  // still runs this boot
  // A slot that runs nothing goes without a reboot.
  answer = this->post(R"({"slot":2,"action":"clear"})");
  EXPECT_EQ(answer.message, "Cleared");
  EXPECT_EQ(this->post(R"({"slot":2,"action":"clear"})").message, "Nothing changed");
  EXPECT_EQ(this->post(R"({"slot":4,"action":"clear"})").message, "Nothing changed");
  // A clear ignores the rest of the body.
  EXPECT_EQ(this->post(R"({"slot":3,"action":"clear","name":7})").message, "Nothing changed");
}

TEST_F(ComponentTest, EditingASlotThatDoesNotRunNeedsNoReboot) {
  SlotConfig disabled = slot_of("Spare", "spare");
  disabled.enabled = false;
  this->plant({disabled});
  this->boot();
  const Answer answer = this->post(R"({"slot":1,"enabled":false,"name":"Spare 2","topic":"other","kind":"sensor"})");
  EXPECT_EQ(answer.message, "Saved");
  EXPECT_FALSE(answer.reboot_required);
}

// An enabled slot that did not start runs nothing either way, so clearing or disabling it waits
// for no reboot; fixing it does.
TEST_F(ComponentTest, ASlotThatDidNotStartIsPendingOnlyOnceTheNextBootWouldRunIt) {
  SlotConfig taken = slot_of("Input 1", "a", SlotKind::BINARY_SENSOR);  // the name of a YAML input
  SlotConfig wildcard = slot_of("Wild", "a/#");
  this->plant({taken, wildcard});
  TestSubscriptions &s = this->boot();
  ASSERT_FALSE(s.active(0));
  ASSERT_FALSE(s.active(1));
  EXPECT_FALSE(s.reboot_required());
  EXPECT_FALSE(this->get()["slots"][0]["pending"].as<bool>());

  // Turned off, under a name a save takes.
  Answer answer = this->post(R"({"slot":1,"enabled":false,"name":"Spare","topic":"a","kind":"binary_sensor"})");
  EXPECT_EQ(answer.message, "Saved");
  EXPECT_FALSE(answer.reboot_required);
  answer = this->post(R"({"slot":2,"action":"clear"})");
  EXPECT_EQ(answer.message, "Cleared");
  EXPECT_FALSE(answer.reboot_required);

  answer = this->post(R"({"slot":1,"enabled":true,"name":"Door","topic":"a","kind":"binary_sensor"})");
  EXPECT_EQ(answer.message, "Saved; applies after a reboot");
  EXPECT_TRUE(answer.reboot_required);
  EXPECT_TRUE(this->get()["slots"][0]["pending"].as<bool>());
}

// A running slot turned off waits for the reboot that removes its entity.
TEST_F(ComponentTest, DisablingARunningSlotWaitsForTheReboot) {
  this->plant({outdoor()});
  this->boot();
  const Answer answer = this->post(
      R"({"slot":1,"enabled":false,"name":"Outdoor temperature","topic":"zigbee2mqtt/outdoor","kind":"sensor",)"
      R"("json_path":"temperature","unit":"°C","decimals":2})");
  EXPECT_EQ(answer.message, "Saved; applies after a reboot");
  EXPECT_TRUE(answer.reboot_required);
}

TEST_F(ComponentTest, RefusedBodies) {
  this->boot();
  const std::string range = "'slot' must be a whole number from 1 to 4";
  for (const char *body : {R"({"action":"clear"})", R"({"slot":0,"action":"clear"})", R"({"slot":5,"action":"clear"})",
                           R"({"slot":300,"action":"clear"})", R"({"slot":"1","action":"clear"})",
                           R"({"slot":1.5,"action":"clear"})", R"({"slot":true})"}) {
    SCOPED_TRACE(body);
    const Answer answer = this->post(body);
    EXPECT_EQ(answer.result, Result::INVALID);
    EXPECT_EQ(answer.message, range);
    EXPECT_EQ(MqttSubscriptions::http_status(answer.result), 400);
  }
  EXPECT_EQ(this->post(R"({"slot":1,"action":"remove"})").message, "'action' must be 'clear'");
  EXPECT_EQ(this->post(R"({"slot":1,"action":null})").message, "'action' must be 'clear'");
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor","unit":"K"})").message,
            "'unit' is not one this firmware offers");
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"topic":"a","kind":"sensor"})").message, "'name' is required");
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","kind":"sensor"})").message, "'topic' is required");
  EXPECT_EQ(this->post(R"({"slot":1,"enabled":true,"name":"A","topic":"a","kind":"sensor","x":1})").message,
            "'x' is not a slot field");
  EXPECT_FALSE(exists(this->file()));
  EXPECT_EQ(MqttSubscriptions::http_status(Result::OK), 200);
}

// A Backup restore or a /files upload says nothing; the check notices the file changed.
TEST_F(ComponentTest, AFileRewrittenBehindItsBackIsNoticed) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.set_check_interval(10); });
  EXPECT_FALSE(s.reboot_required());
  SlotConfig moved = outdoor();
  moved.topic = "zigbee2mqtt/outdoor_sensor";
  this->plant({moved});
  EXPECT_FALSE(s.reboot_required());
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  App.scheduler.call(millis());
  EXPECT_TRUE(s.reboot_required());
  // Put back as it booted: the GET's look reads it, and the reboot is no longer due.
  this->plant({outdoor()});
  JsonDocument doc = this->get();
  EXPECT_FALSE(doc["reboot_required"].as<bool>());
}

// The check goes by size and time alone: a rewrite that keeps both goes unseen until a read,
// and one that only moves the time is read again.
TEST_F(ComponentTest, TheCheckSkipsAnUnchangedFileAndNoticesANewTime) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot([](TestSubscriptions &s) { s.set_check_interval(10); });
  struct stat before;
  ASSERT_EQ(stat(this->file().c_str(), &before), 0);
  SlotConfig moved = outdoor();
  moved.topic = "zigbee2mqtt/outdoox";  // as long as the topic it replaces
  this->plant({moved});
  struct utimbuf times{before.st_atime, before.st_mtime};
  ASSERT_EQ(utime(this->file().c_str(), &times), 0);
  struct stat after;
  ASSERT_EQ(stat(this->file().c_str(), &after), 0);
  ASSERT_EQ(after.st_size, before.st_size);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_FALSE(s.reboot_required());

  times.modtime = before.st_mtime + 10;
  ASSERT_EQ(utime(this->file().c_str(), &times), 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  App.scheduler.call(millis());
  EXPECT_TRUE(s.reboot_required());
}

TEST_F(ComponentTest, TheGetShape) {
  this->plant({outdoor(), slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->online();
  s.now = 5000;
  this->deliver("zigbee2mqtt/outdoor", R"({"battery":97,"temperature":21.4,"humidity":48})");
  s.now = 17500;
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["max_slots"], 4);
  EXPECT_EQ(doc["reboot_required"], false);
  EXPECT_EQ(doc["suspended"], false);
  EXPECT_TRUE(doc["file_error"].isNull());
  ASSERT_EQ(doc["units"].size(), 2u);
  EXPECT_EQ(doc["units"][0], "°C");
  EXPECT_TRUE(doc["reserved_names"].isNull());
  EXPECT_FALSE(doc["reserved_names"].isUnbound());
  ASSERT_EQ(doc["slots"].size(), 4u);

  JsonObject first = doc["slots"][0];
  EXPECT_EQ(first["slot"], 1);
  EXPECT_EQ(first["enabled"], true);
  EXPECT_EQ(first["name"], "Outdoor temperature");
  EXPECT_EQ(first["topic"], "zigbee2mqtt/outdoor");
  EXPECT_EQ(first["kind"], "sensor");
  EXPECT_EQ(first["json_path"], "temperature");
  EXPECT_EQ(first["unit"], "°C");
  EXPECT_EQ(first["decimals"], 2);
  EXPECT_EQ(first["payload_on"], "ON");
  EXPECT_EQ(first["payload_off"], "OFF");
  EXPECT_EQ(first["pending"], false);
  EXPECT_EQ(first["entity"]["domain"], "sensor");
  EXPECT_EQ(first["entity"]["name"], "Outdoor temperature");
  EXPECT_EQ(first["status"]["state"], "ok");
  EXPECT_EQ(first["status"]["value"], "21.40 °C");
  EXPECT_EQ(first["status"]["raw"], R"({"battery":97,"temperature":21.4,"humidity":48})");
  EXPECT_TRUE(first["status"]["error"].isNull());
  EXPECT_EQ(first["status"]["age_s"], 12);

  JsonObject door = doc["slots"][1];
  EXPECT_EQ(door["entity"]["domain"], "binary_sensor");
  EXPECT_EQ(door["status"]["state"], "waiting");
  EXPECT_EQ(door["status"]["value"], "");
  EXPECT_TRUE(door["status"]["age_s"].isNull());

  JsonObject empty = doc["slots"][3];
  EXPECT_EQ(empty["slot"], 4);
  EXPECT_EQ(empty["enabled"], false);
  EXPECT_EQ(empty["topic"], "");
  EXPECT_EQ(empty["decimals"], 1);
  EXPECT_TRUE(empty["entity"].isNull());
  EXPECT_EQ(empty["status"]["state"], "off");
  EXPECT_TRUE(empty["status"]["error"].isNull());
}

// A retained value that never changes is as old as the uptime, which outlasts millis()' wrap.
TEST_F(ComponentTest, AValuesAgeOutlastsTheMillisWrap) {
  this->plant({outdoor()});
  TestSubscriptions &s = this->boot();
  this->online();
  s.now = 5000;
  this->deliver("zigbee2mqtt/outdoor", R"({"temperature":21.4})");
  s.now = 5000 + 50ULL * 86400 * 1000;
  JsonDocument doc = this->get();
  EXPECT_EQ(doc["slots"][0]["status"]["age_s"].as<uint64_t>(), 50ULL * 86400);
}

TEST_F(ComponentTest, DumpConfigNamesWhatRunsAndWhy) {
  this->plant({outdoor(), slot_of("Bad", "a+b")});
  TestSubscriptions &s = this->boot();
  LogCapture::instance().clear();
  s.dump_config();
  EXPECT_EQ(LogCapture::instance().count("Slots running: 1 of 4"), 1u);
  EXPECT_EQ(LogCapture::instance().count("'Outdoor temperature' (sensor) on 'zigbee2mqtt/outdoor'"), 1u);
  EXPECT_EQ(LogCapture::instance().count("Slot 2: off, invalid:"), 1u);
}

}  // namespace esphome::mqtt_subscriptions::testing
