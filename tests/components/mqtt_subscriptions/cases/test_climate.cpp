#include <cmath>
#include "common.h"
#include "esphome/components/climate_hub/climate_hub.h"
#include "esphome/components/climate_hub/entity_lookup.h"

namespace esphome::mqtt_subscriptions::testing {

// No thermostat runs on a Number slot in this release: a value the broker keeps comes back after
// every reconnect as though it were a new reading (#447). The hub refuses one at a save, and a
// thermostat whose file names one waits as it would for a sensor that is not there; the editor
// lists no slot (the same climate_hub::is_mqtt_subscription()). On the device the slots set up at
// 803 and the hub at 599.5 (DATA - 0.5), so the slots' entities are there when the hub loads its
// files; here the hub comes after the slots too.
class SlotsAndThermostatsTest : public SlotsTest {
 protected:
  void SetUp() override {
    SlotsTest::SetUp();
    entities().relay1.publish_state(false);
  }

  void thermostat_file(const char *id, const char *sensor) {
    const std::string folder = this->storage.get_base_path() + "/climates";
    mkdir(folder.c_str(), 0755);
    write_text(folder + "/" + id + ".json",
               std::string(R"({"version":1,"id":")") + id + R"(","name":"Hall","enabled":true,"kind":"bang_bang",)" +
                   R"("sensor_id":")" + sensor + R"(","heat":{"relay_id":"relay_1"},"cool":{"relay_id":""},)" +
                   R"("mode":"heat","setpoint":21})");
  }

  // Over the slots' storage, after the slots, with one climate place of the two test.yaml
  // reserves. Never freed: App keeps its pool's climate entity, which the entity mark leaves.
  climate_hub::ClimateHub &hub() {
    auto *hub = new climate_hub::ClimateHub();
    hub->set_storage(&this->storage);
    hub->set_folder_path("climates");
    hub->set_max_controllers(1);
    hub->setup();
    return *hub;
  }

  static climate_hub::ClimateConfig draft(const char *sensor) {
    climate_hub::ClimateConfig config;
    config.name = "Hall";
    config.kind = climate_hub::ControlKind::BANG_BANG;
    config.sensor_id = sensor;
    config.heat.relay_id = "relay_1";
    config.mode = climate_hub::HubMode::HEAT;
    return config;
  }
};

static sensor::Sensor *slot_sensor(const char *object_id) { return climate_hub::find_sensor(object_id); }

TEST_F(SlotsAndThermostatsTest, ASlotIsNoThermostatSensor) {
  SlotConfig outdoor = slot_of("Outdoor", "z2m/outdoor");
  outdoor.unit = "°C";
  this->plant({outdoor});
  this->boot();
  this->online();
  this->deliver("z2m/outdoor", "21");
  sensor::Sensor *sensor = slot_sensor("outdoor");
  ASSERT_NE(sensor, nullptr);
  EXPECT_TRUE(climate_hub::is_mqtt_subscription(*sensor));
  EXPECT_FALSE(climate_hub::is_mqtt_subscription(entities().relay1));

  climate_hub::ClimateHub &hub = this->hub();
  const climate_hub::Result result = hub.create(draft("outdoor"));
  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.code, 400);
  EXPECT_EQ(result.error, "\"Outdoor\" is an MQTT subscription, which a thermostat does not run on");
  EXPECT_TRUE(hub.store().all().empty());
  // Not shown as a room temperature either
  EXPECT_TRUE(std::isnan(hub.sensor_reading("outdoor")));
}

TEST_F(SlotsAndThermostatsTest, AThermostatWhoseFileNamesASlotWaitsAsForAMissingSensor) {
  SlotConfig outdoor = slot_of("Outdoor", "z2m/outdoor");
  outdoor.unit = "°C";
  this->plant({outdoor});
  this->thermostat_file("hall", "outdoor");
  this->boot();
  this->online();
  this->deliver("z2m/outdoor", "15");

  climate_hub::ClimateHub &hub = this->hub();
  ASSERT_EQ(hub.store().all().size(), 1u);
  EXPECT_FALSE(hub.is_running("hall"));
  EXPECT_EQ(hub.waiting_reason("hall"),
            "not started: sensor 'outdoor' is an MQTT subscription, which a thermostat does not run on");
  // It holds nothing: a reading below the setpoint moves no relay
  this->deliver("z2m/outdoor", "10");
  EXPECT_FALSE(entities().relay1.state);
  EXPECT_EQ(hub.claimed_by("relay_1"), "");
}

}  // namespace esphome::mqtt_subscriptions::testing
