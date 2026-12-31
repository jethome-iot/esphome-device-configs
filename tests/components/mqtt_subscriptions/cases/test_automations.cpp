#include "common.h"
#include "esphome/components/automations/automation_storage.h"
#include "esphome/components/bindings/bindings.h"
#include "esphome/components/config_json/config_json.h"
#include "esphome/components/virtual_inputs/virtual_inputs.h"

namespace esphome::mqtt_subscriptions::testing {

// A Number slot is a "Temperature" to the rule engine and an On/Off slot an "Input"; an On/Off
// slot can be a relay's bound input and a virtual input's source. On the device the config keeper
// sets up at 805, the slots at 803, the virtual inputs at 802, the switch settings (which set the
// binding) at 801, bindings at 599.25 (DATA - 0.75) and the engine at 599, all before the client
// connects. Here the keeper comes with the pool, after the slots, which read nothing of it.
class SlotsDriveTest : public SlotsTest {
 protected:
  void SetUp() override {
    SlotsTest::SetUp();
    Entities &e = entities();
    e.relay1.publish_state(false);
    e.relay2.publish_state(false);
  }

  void rule(const char *file, const char *json) {
    const std::string folder = this->storage.get_base_path() + "/automations";
    mkdir(folder.c_str(), 0755);
    write_text(folder + "/" + file, json);
  }

  // Never freed: the slots' entities keep a callback into each.
  automations::AutomationStorage &engine() {
    auto *engine = new automations::AutomationStorage();
    engine->set_storage(&this->storage);
    engine->set_folder_path("automations");
    engine->setup();
    return *engine;
  }

  // The virtual inputs over the same storage, after the slots. Never freed: App keeps the pool's
  // entities, and a slot's entity its callback into the pool.
  virtual_inputs::VirtualInputs &pool() {
    auto *keeper = new config_json::ConfigJsonKeeper();
    keeper->set_storage(&this->storage);
    keeper->setup();
    auto *pool = new virtual_inputs::VirtualInputs();
    pool->set_max_inputs(1);
    pool->set_keeper(keeper);
    pool->setup();
    return *pool;
  }
};

static binary_sensor::BinarySensor *virtual_input_1() {
  for (auto *sensor : App.get_binary_sensors()) {
    if (sensor->get_object_id_hash() == fnv1_hash("virtual_input_1"))
      return sensor;
  }
  return nullptr;
}

TEST_F(SlotsDriveTest, ANumberSlotIsATemperatureTrigger) {
  this->rule("warm.json",
             R"({"id":1,"name":"Warm","enabled":true,"mode":"single",)"
             R"("triggers":[{"source":"temperature","type":"above","object_id":"outdoor","threshold":25}],)"
             R"("actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})");
  this->plant({slot_of("Outdoor", "z2m/outdoor")});
  this->boot();
  automations::AutomationStorage &engine = this->engine();
  ASSERT_EQ(engine.configs().size(), 1u);
  this->online();
  this->deliver("z2m/outdoor", "21");
  EXPECT_FALSE(entities().relay1.state);
  this->deliver("z2m/outdoor", "26.5");
  EXPECT_TRUE(entities().relay1.state);
}

TEST_F(SlotsDriveTest, AnOnOffSlotIsAnInputTrigger) {
  this->rule("door.json", R"({"id":2,"name":"Door","enabled":true,"mode":"single",)"
                          R"("triggers":[{"source":"input","type":"press","object_id":"door"}],)"
                          R"("actions":[{"source":"switch","type":"toggle","object_id":"relay_1"}]})");
  this->plant({slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR)});
  this->boot();
  this->engine();
  this->online();
  // The retained state on connect is a level, not a press.
  this->deliver("z2m/door", "ON");
  EXPECT_FALSE(entities().relay1.state);
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay1.state);
  // So is the first value after a message the slot could not read, whatever came before it.
  this->deliver("z2m/door", "open");
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay1.state);
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "open");
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay1.state);
  // Edges count again after it.
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "ON");
  EXPECT_FALSE(entities().relay1.state);
}

TEST_F(SlotsDriveTest, AnOnOffSlotsFirstOffIsNoRelease) {
  this->rule("door.json", R"({"id":3,"name":"Door","enabled":true,"mode":"single",)"
                          R"("triggers":[{"source":"input","type":"release","object_id":"door"}],)"
                          R"("actions":[{"source":"switch","type":"toggle","object_id":"relay_1"}]})");
  this->plant({slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR)});
  this->boot();
  this->engine();
  this->online();
  // The retained state on connect is a level, not a release.
  this->deliver("z2m/door", "OFF");
  EXPECT_FALSE(entities().relay1.state);
  this->deliver("z2m/door", "ON");
  this->deliver("z2m/door", "OFF");
  EXPECT_TRUE(entities().relay1.state);
  // Nor is an OFF after a message the slot could not read.
  this->deliver("z2m/door", "ON");
  this->deliver("z2m/door", "open");
  this->deliver("z2m/door", "OFF");
  EXPECT_TRUE(entities().relay1.state);
}

TEST_F(SlotsDriveTest, AnOnOffSlotIsABoundInput) {
  this->plant({slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR)});
  this->boot();
  // One per boot, as on the device, and never freed: this boot's Door keeps a callback into it.
  auto *bindings = new bindings::BindingsManager();
  bindings->set_binding(fnv1_hash("relay_2"), fnv1_hash("door"), bindings::BindingMode::FOLLOW);
  entities().relay2.publish_state(true);
  bindings->setup();
  // No message yet, so no level: the relay keeps the state it started in.
  EXPECT_TRUE(entities().relay2.state);
  this->online();
  // Follow takes the first value too: it is the state the relay should be in.
  this->deliver("z2m/door", "OFF");
  EXPECT_FALSE(entities().relay2.state);
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay2.state);
  // While a message the slot could not read leaves it unknown, the relay stays as it is; the
  // first value after it is taken.
  this->deliver("z2m/door", "open");
  EXPECT_TRUE(entities().relay2.state);
  this->deliver("z2m/door", "OFF");
  EXPECT_FALSE(entities().relay2.state);
  // The retained value a reconnect brings back, equal to the last, is no new state: a relay
  // switched by hand while MQTT was down stays as it is, as it would for a board input.
  this->deliver("z2m/door", "ON");
  this->client->drop_for_test(mqtt::MQTTClientDisconnectReason::TCP_DISCONNECTED);
  entities().relay2.turn_off();
  this->online();
  this->deliver("z2m/door", "ON");
  EXPECT_FALSE(entities().relay2.state);
  // The binding still holds: a change drives the relay again.
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay2.state);
  bindings->remove_binding(fnv1_hash("relay_2"));
}

// Toggle goes by rising edges, so neither the first value nor the first after a message the slot
// could not read flips the relay.
TEST_F(SlotsDriveTest, AnOnOffSlotIsAToggleBindingsInput) {
  this->plant({slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR)});
  this->boot();
  auto *bindings = new bindings::BindingsManager();
  bindings->set_binding(fnv1_hash("relay_2"), fnv1_hash("door"), bindings::BindingMode::TOGGLE);
  bindings->setup();
  this->online();
  this->deliver("z2m/door", "ON");
  EXPECT_FALSE(entities().relay2.state);
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay2.state);
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "open");
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(entities().relay2.state);
  this->deliver("z2m/door", "OFF");
  this->deliver("z2m/door", "ON");
  EXPECT_FALSE(entities().relay2.state);
  bindings->remove_binding(fnv1_hash("relay_2"));
}

// The pool finds the slot it loads as its source at boot, before the slot has a value; the
// slot's first value and one after a message it could not read reach it all the same.
TEST_F(SlotsDriveTest, AnOnOffSlotIsAVirtualInputsSource) {
  this->plant({slot_of("Door", "z2m/door", SlotKind::BINARY_SENSOR)});
  this->boot();
  virtual_inputs::InputConfig follow;
  follow.source = "door";
  ASSERT_TRUE(this->pool().save(0, follow));

  this->reboot();
  ASSERT_TRUE(this->pool().configured(0));
  binary_sensor::BinarySensor *input = virtual_input_1();
  ASSERT_NE(input, nullptr);
  EXPECT_FALSE(input->is_internal());
  EXPECT_FALSE(input->has_state());
  this->online();
  // The retained state on connect.
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(input->state);
  this->deliver("z2m/door", "OFF");
  EXPECT_FALSE(input->state);
  this->deliver("z2m/door", "ON");
  EXPECT_TRUE(input->state);
  // The input keeps its value while the slot has none.
  this->deliver("z2m/door", "open");
  EXPECT_FALSE(this->subs->binary(0)->has_state());
  EXPECT_TRUE(input->has_state());
  EXPECT_TRUE(input->state);
  this->deliver("z2m/door", "OFF");
  EXPECT_FALSE(input->state);
}

}  // namespace esphome::mqtt_subscriptions::testing
