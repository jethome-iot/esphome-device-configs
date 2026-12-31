#include "common.h"

#include <sys/stat.h>

#include <fstream>

namespace esphome::web_device_dashboard::testing {

TEST_F(Dashboard, EntitiesListsOneEntryPerEntityWithSettings) {
  Reply reply = this->get("/api/device/entities");
  ASSERT_EQ(reply.code, 200);
  JsonVariant switches = reply["switch"];
  ASSERT_EQ(switches.size(), 1u) << reply.body;  // the internal and the config switches are left out
  EXPECT_EQ(switches[0]["source_name"].as<std::string>(), "relay_1");
  EXPECT_EQ(switches[0]["name"].as<std::string>(), "Relay 1");
  EXPECT_EQ(switches[0]["label"].as<std::string>(), "");
  EXPECT_TRUE(switches[0]["label"].is<const char *>()) << reply.body;  // there, empty: no label
  JsonVariant inputs = reply["binary_sensor"];
  ASSERT_EQ(inputs.size(), 1u) << reply.body;
  EXPECT_EQ(inputs[0]["source_name"].as<std::string>(), "in_1");
  EXPECT_EQ(inputs[0]["name"].as<std::string>(), "In 1");
  EXPECT_EQ(inputs[0]["label"].as<std::string>(), "");
}

// The page shows the labels without reading every record; each type answers for its own.
TEST_F(Dashboard, EntitiesCarriesEachEntitysLabel) {
  store().sw.seed("relay_1", false, "Свет на кухне");
  store().bs.seed("in_1", false, "Door");
  store().bs.seed("relay_1", false, "not this one");  // a binary_sensor record says nothing about a switch
  Reply reply = this->get("/api/device/entities");
  ASSERT_EQ(reply.code, 200);
  EXPECT_EQ(reply["switch"][0]["label"].as<std::string>(), "Свет на кухне") << reply.body;
  EXPECT_EQ(reply["switch"][0]["name"].as<std::string>(), "Relay 1");
  EXPECT_EQ(reply["binary_sensor"][0]["label"].as<std::string>(), "Door") << reply.body;
}

// entity_config takes no record for a config entity, so the page is not offered one.
TEST_F(Dashboard, EntitiesLeavesOutConfigEntities) {
  Reply reply = this->get("/api/device/entities");
  ASSERT_EQ(reply.code, 200);
  for (const char *type : {"switch", "binary_sensor"}) {
    for (JsonVariant entry : reply[type].as<JsonArray>()) {
      EXPECT_NE(entry["source_name"].as<std::string>(), "config_switch") << reply.body;
      EXPECT_NE(entry["source_name"].as<std::string>(), "config_input") << reply.body;
    }
  }
  EXPECT_EQ(reply["switch"][0]["source_name"].as<std::string>(), "relay_1") << reply.body;
  EXPECT_EQ(reply["binary_sensor"][0]["source_name"].as<std::string>(), "in_1") << reply.body;
}

TEST_F(Dashboard, EntitiesLeavesOutASettingsTypeItHasNoEntityKindFor) {
  // The index is keyed by the settings types the keeper holds, and it knows two of them.
  store().other.seed("whatever", false);
  Reply reply = this->get("/api/device/entities");
  EXPECT_TRUE(reply["test"].isNull()) << reply.body;
  EXPECT_EQ(reply.json.size(), 2u) << reply.body;
}

TEST_F(Dashboard, EntitiesIsEmptyWithoutAKeeper) {
  config_json::global_config_json_keeper = nullptr;
  Reply reply = this->get("/api/device/entities");
  EXPECT_EQ(reply.code, 200);
  EXPECT_EQ(reply.body, "{}");
}

TEST_F(Dashboard, EntitySettingsNeedsAType) {
  Reply reply = this->get("/api/device/entity-settings");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Query parameter 'type' is required");
}

TEST_F(Dashboard, EntitySettingsRefusesATypeNobodyRegistered) {
  Reply reply = this->get("/api/device/entity-settings?type=light");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Settings type not found");
}

TEST_F(Dashboard, EntitySettingsReturnsEveryRecordOfAType) {
  ASSERT_EQ(this->post("/api/device/entity-settings", UPDATE_RELAY_1).code, 200);
  Reply reply = this->get("/api/device/entity-settings?type=switch");
  ASSERT_EQ(reply.code, 200);
  EXPECT_EQ(reply["type"].as<std::string>(), "switch");
  ASSERT_EQ(reply["records"].size(), 1u) << reply.body;
  EXPECT_EQ(reply["records"][0]["source_name"].as<std::string>(), "relay_1");
  EXPECT_TRUE(reply["records"][0]["inverted"].as<bool>());
}

TEST_F(Dashboard, EntitySettingsCanBeNarrowedToOneEntity) {
  ASSERT_EQ(this->post("/api/device/entity-settings", UPDATE_RELAY_1).code, 200);
  store().sw.seed("relay_2", false);

  Reply all = this->get("/api/device/entity-settings?type=switch");
  EXPECT_EQ(all["records"].size(), 2u);
  Reply one = this->get("/api/device/entity-settings?type=switch&source_name=relay_2");
  ASSERT_EQ(one["records"].size(), 1u) << one.body;
  EXPECT_EQ(one["records"][0]["source_name"].as<std::string>(), "relay_2");
}

TEST_F(Dashboard, EntitySettingsIsUnavailableWithoutAKeeper) {
  config_json::global_config_json_keeper = nullptr;
  Reply read = this->get("/api/device/entity-settings?type=switch");
  EXPECT_EQ(read.code, 503);
  EXPECT_EQ(read.error(), "Config JSON keeper not available");
  Reply write = this->post("/api/device/entity-settings", UPDATE_RELAY_1);
  EXPECT_EQ(write.code, 503);
  EXPECT_EQ(write.error(), "Config JSON keeper not available");
}

// A keeper that is there but cannot write: applying the change would answer 200 for something
// the next reboot drops, so the write is refused and nothing is applied.
TEST_F(Dashboard, EntitySettingsRefusesAWriteAKeeperCannotPersist) {
  config_json::global_config_json_keeper = &store().failed;
  Reply write = this->post("/api/device/entity-settings", UPDATE_RELAY_1);
  EXPECT_EQ(write.code, 503);
  EXPECT_EQ(write.error(), "Settings storage unavailable");
  EXPECT_EQ(store().sw.size(), 0u);
}

// A type whose file was there at boot and did not load: writing it would drop the records it
// holds, so the write is refused and nothing is applied.
TEST_F(Dashboard, EntitySettingsRefusesAWriteOverAFileThatDidNotLoad) {
  mkdir(".storage/config", 0755);
  {
    std::ofstream damaged(".storage/config/switch.json");
    damaged << R"({"version":1,"records":[{"source_name":"relay_1","inver)";
  }
  store().unread.set_storage(&this->storage);
  store().unread.setup();
  ::remove(".storage/config/switch.json");
  config_json::global_config_json_keeper = &store().unread;
  Reply write = this->post("/api/device/entity-settings", UPDATE_RELAY_1);
  EXPECT_EQ(write.code, 503);
  EXPECT_EQ(write.error(), "The settings file did not load at boot");
  EXPECT_EQ(store().sw.size(), 0u);
  EXPECT_FALSE(store().unread.file_loaded(&store().sw));
  EXPECT_TRUE(store().unread.file_loaded(&store().bs));
}

TEST_F(Dashboard, APostOfSomethingThatIsNotAnObjectIsRefused) {
  for (const char *body : {"not json", "[]", "\"switch\"", "42"}) {
    Reply reply = this->post("/api/device/entity-settings", body);
    EXPECT_EQ(reply.code, 400) << body;
    EXPECT_EQ(reply.error(), "Invalid JSON") << body;
  }
}

TEST_F(Dashboard, APostWithoutATypeIsRefused) {
  for (const char *body : {R"({"source_name":"relay_1"})", R"({"type":"","source_name":"relay_1"})"}) {
    Reply reply = this->post("/api/device/entity-settings", body);
    EXPECT_EQ(reply.code, 400) << body;
    EXPECT_EQ(reply.error(), "'type' is required") << body;
  }
}

// The same type check the system routes and the credentials take: a cross-site form's body
// never reads as this API's JSON.
TEST_F(Dashboard, APostRefusesABodyThatDoesNotSayItIsJson) {
  for (const char *type : {"text/plain", "text/plain;charset=UTF-8", "", "application/x-www-form-urlencoded"}) {
    Reply reply = this->call(HTTP_POST, "/api/device/entity-settings", UPDATE_RELAY_1, 512, type);
    EXPECT_EQ(reply.code, 415) << type;
    EXPECT_EQ(reply.error(), "Expected Content-Type: application/json") << type;
  }
  EXPECT_EQ(store().sw.report(), "");
}

TEST_F(Dashboard, APostWhoseSettingsIsNotAnObjectIsRefused) {
  store().sw.seed("relay_1", true);
  for (const char *body : {R"({"type":"switch","source_name":"relay_1","settings":"yes"})",
                           R"({"type":"switch","source_name":"relay_1","settings":5})",
                           R"({"type":"switch","source_name":"relay_1","settings":null})"}) {
    Reply reply = this->post("/api/device/entity-settings", body);
    EXPECT_EQ(reply.code, 400) << body;
    EXPECT_EQ(reply.error(), "'settings' must be an object") << body;
  }
  // Read as an empty object, the write would have saved the record at its defaults.
  EXPECT_TRUE(store().sw.find("relay_1")->inverted);
}

TEST_F(Dashboard, APostWhoseActionIsNotDeleteIsRefused) {
  store().sw.seed("relay_1", true);
  for (const char *body : {R"({"type":"switch","source_name":"relay_1","action":"deletee"})",
                           R"({"type":"switch","source_name":"relay_1","action":"update"})",
                           R"({"type":"switch","source_name":"relay_1","action":7})",
                           R"({"type":"switch","source_name":"relay_1","action":null})"}) {
    Reply reply = this->post("/api/device/entity-settings", body);
    EXPECT_EQ(reply.code, 400) << body;
    EXPECT_EQ(reply.error(), "'action' must be 'delete'") << body;
  }
  // Read as an update, a misspelled delete would have saved the record at its defaults.
  EXPECT_TRUE(store().sw.find("relay_1")->inverted);
}

TEST_F(Dashboard, APostOfATypeNobodyRegisteredIsRefused) {
  Reply reply = this->post("/api/device/entity-settings", R"({"type":"light","source_name":"lamp"})");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Settings type not found");
}

TEST_F(Dashboard, APostTheSettingsTypeRejectsIsRefused) {
  Reply reply = this->post("/api/device/entity-settings", R"({"type":"switch","settings":{"inverted":true}})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Failed to update settings record");
  EXPECT_EQ(store().sw.report(), "");
}

// The type turned down a sound request over the device's state: a 409 that says why, and the
// next request is judged on its own.
TEST_F(Dashboard, APostTheDevicesStateStandsInTheWayOfIsAConflict) {
  store().sw.conflict_with = "\"Relay 1\" is driven by \"Living room\": stop that thermostat to change Inverted";
  Reply reply = this->post("/api/device/entity-settings", UPDATE_RELAY_1);
  EXPECT_EQ(reply.code, 409);
  EXPECT_EQ(reply.error(), "\"Relay 1\" is driven by \"Living room\": stop that thermostat to change Inverted");
  EXPECT_EQ(store().sw.report(), "");
  EXPECT_FALSE(store().keeper.is_save_pending());

  store().sw.conflict_with.clear();
  reply = this->post("/api/device/entity-settings", R"({"type":"switch","settings":{"inverted":true}})");
  EXPECT_EQ(reply.code, 400) << "the last refusal does not stick";
  EXPECT_EQ(reply.error(), "Failed to update settings record");
  EXPECT_EQ(this->post("/api/device/entity-settings", UPDATE_RELAY_1).code, 200);
}

TEST_F(Dashboard, APostUpdatesTheRecordAndSchedulesTheSave) {
  Reply reply = this->post("/api/device/entity-settings", UPDATE_RELAY_1);
  ASSERT_EQ(reply.code, 200);
  EXPECT_TRUE(reply.success());
  EXPECT_EQ(reply.message(), "Settings updated");
  EXPECT_EQ(store().sw.report(), "relay_1=1");
  EXPECT_TRUE(store().keeper.is_save_pending());
}

TEST_F(Dashboard, TheRecordIsAppliedAsPartOfTheWrite) {
  ASSERT_EQ(this->post("/api/device/entity-settings", UPDATE_RELAY_1).code, 200);
  // The whole write runs on the loop task, apply included, so the answer describes a device
  // that has already changed. A host build has one task and reaches this inline; the crossing
  // itself is ESP32-only and is checked in QEMU.
  EXPECT_EQ(store().sw.applied, std::vector<std::string>{"relay_1"});
}

TEST_F(Dashboard, EachSettingsTypeIsAddressedOnItsOwn) {
  ASSERT_EQ(this->post("/api/device/entity-settings", UPDATE_RELAY_1).code, 200);
  ASSERT_EQ(this->post("/api/device/entity-settings",
                       R"({"type":"binary_sensor","source_name":"in_1","settings":{"inverted":true}})")
                .code,
            200);
  EXPECT_EQ(store().sw.report(), "relay_1=1");
  EXPECT_EQ(store().bs.report(), "in_1=1");
}

TEST_F(Dashboard, ADeleteRemovesTheRecord) {
  ASSERT_EQ(this->post("/api/device/entity-settings", UPDATE_RELAY_1).code, 200);
  this->loop();  // the update is applied before the next request, as it is on a device
  Reply reply = this->post("/api/device/entity-settings", DELETE_RELAY_1);
  EXPECT_EQ(reply.code, 200);
  EXPECT_TRUE(reply.success());
  EXPECT_EQ(reply.message(), "Entity was removed");
  EXPECT_EQ(store().sw.report(), "");
}

TEST_F(Dashboard, ADeleteOfSomethingThatIsNotThereIsRefused) {
  Reply reply = this->post("/api/device/entity-settings", DELETE_RELAY_1);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Cannot delete: record not found");
}

TEST_F(Dashboard, MetaDescribesEverySettingsTypeTheKeeperHolds) {
  Reply reply = this->get("/api/device/entity-settings-meta");
  ASSERT_EQ(reply.code, 200);
  JsonVariant settings = reply["settings"];
  ASSERT_FALSE(settings.isNull()) << reply.body;
  EXPECT_EQ(settings["switch"]["fields"][0].as<std::string>(), "inverted");
  EXPECT_EQ(settings["binary_sensor"]["fields"][0].as<std::string>(), "inverted");
  EXPECT_EQ(settings["test"]["fields"][0].as<std::string>(), "inverted");
}

TEST_F(Dashboard, MetaIsAnEmptyMapWithoutAKeeper) {
  config_json::global_config_json_keeper = nullptr;
  Reply reply = this->get("/api/device/entity-settings-meta");
  EXPECT_EQ(reply.code, 200);
  EXPECT_EQ(reply.body, R"({"settings":{}})");
}

}  // namespace esphome::web_device_dashboard::testing
