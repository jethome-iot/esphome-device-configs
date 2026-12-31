#include "common.h"

namespace esphome::mqtt_config::testing {

// What a test delivers reaches the callbacks a device would call: the stand-in's matcher is
// upstream's, quirk included.
TEST(MqttStandIn, MatchesTopicsAsUpstreamDoes) {
  using mqtt::topic_match;
  EXPECT_TRUE(topic_match("sport/tennis", "sport/tennis"));
  EXPECT_FALSE(topic_match("sport/tennis", "sport/golf"));
  EXPECT_TRUE(topic_match("sport/tennis", "sport/+"));
  EXPECT_FALSE(topic_match("sport/tennis/player1", "sport/+"));
  EXPECT_TRUE(topic_match("sport/tennis", "sport/#"));
  EXPECT_TRUE(topic_match("sport/tennis/player1", "sport/#"));
  EXPECT_TRUE(topic_match("sport", "#"));
  // MQTT 3.1.1 counts zero levels under `#`; upstream's matcher does not, and neither does a
  // device, so a message on `sport` never reaches a `sport/#` subscription's callback.
  EXPECT_FALSE(topic_match("sport", "sport/#"));
  // No top-level wildcard reaches a `$` topic.
  EXPECT_FALSE(topic_match("$SYS/load", "#"));
  EXPECT_FALSE(topic_match("$SYS/load", "+/load"));
  EXPECT_TRUE(topic_match("$SYS/load", "$SYS/#"));
}

// A callback that unsubscribes, itself or another, leaves the delivery it runs in whole, as
// upstream's dispatch guard does: the entry goes once the outermost delivery returns.
TEST(MqttStandIn, AnUnsubscribeDuringADeliveryWaitsForItsEnd) {
  name_the_node();
  mqtt::MQTTClientComponent client;
  client.connect_for_test();
  std::vector<std::string> heard;
  client.subscribe(std::string("x/#"), [&](const std::string &, const std::string &) {
    heard.push_back("x/#");
    client.unsubscribe("x/#");
  });
  client.subscribe(std::string("x/1"), [&](const std::string &, const std::string &) { heard.push_back("x/1"); });
  client.subscribe(std::string("x/+"), [&](const std::string &, const std::string &) { heard.push_back("x/+"); });
  client.deliver_for_test("x/1", "v");
  // Each once, none skipped: an entry erased at once would move the next one under the index.
  EXPECT_EQ(heard, (std::vector<std::string>{"x/#", "x/1", "x/+"}));
  ASSERT_EQ(client.subscriptions().size(), 2u);
  EXPECT_EQ(mqtt::topic_of(client.subscriptions()[0]), "x/1");
}

// An entry dropped by an earlier callback hears nothing more of the delivery, though it stays in
// the list until the delivery ends.
TEST(MqttStandIn, AnEntryUnsubscribedDuringADeliveryIsSkipped) {
  name_the_node();
  mqtt::MQTTClientComponent client;
  client.connect_for_test();
  std::vector<std::string> heard;
  size_t during = 0;
  client.subscribe(std::string("x/#"), [&](const std::string &, const std::string &) {
    heard.push_back("x/#");
    client.unsubscribe("x/+");
  });
  client.subscribe(std::string("x/+"), [&](const std::string &, const std::string &) { heard.push_back("x/+"); });
  client.subscribe(std::string("x/1"), [&](const std::string &, const std::string &) {
    heard.push_back("x/1");
    during = client.subscriptions().size();
  });
  client.deliver_for_test("x/1", "v");
  EXPECT_EQ(heard, (std::vector<std::string>{"x/#", "x/1"}));
  EXPECT_EQ(during, 3u);
  ASSERT_EQ(client.subscriptions().size(), 2u);
  EXPECT_EQ(mqtt::topic_of(client.subscriptions()[0]), "x/#");
  EXPECT_EQ(mqtt::topic_of(client.subscriptions()[1]), "x/1");
}

// The broker sends a message only over a connection, on a topic a SUBSCRIBE sent on it asked for.
TEST(MqttStandIn, AMessageComesOnlyForASubscribeThatWentOut) {
  name_the_node();
  mqtt::MQTTClientComponent client;
  for (int i = 0; i < 15; i++)
    client.subscribe("t/" + std::to_string(i), [](const std::string &, const std::string &) {});
  int heard = 0;
  client.subscribe(std::string("probe"), [&](const std::string &, const std::string &) { heard++; });
  client.deliver_for_test("probe", "1");
  EXPECT_EQ(heard, 0);
  client.connect_for_test();
  ASSERT_EQ(client.sent_subscribes.size(), 15u);  // the probe's waits for room in the pool
  client.deliver_for_test("probe", "2");
  EXPECT_EQ(heard, 0);
  client.settle_subscriptions_for_test();
  client.deliver_for_test("probe", "3");
  EXPECT_EQ(heard, 1);
  client.drop_for_test(mqtt::MQTTClientDisconnectReason::TCP_DISCONNECTED);
  client.deliver_for_test("probe", "4");
  EXPECT_EQ(heard, 1);
}

// What the broker sends, the client hands to every entry that matches, sent or not, as upstream's
// on_message() does.
TEST(MqttStandIn, AnEntryNotSentYetHearsWhatASentOneBrought) {
  name_the_node();
  mqtt::MQTTClientComponent client;
  int wide = 0;
  client.subscribe(std::string("a/#"), [&](const std::string &, const std::string &) { wide++; });
  for (int i = 0; i < 14; i++)
    client.subscribe("t/" + std::to_string(i), [](const std::string &, const std::string &) {});
  int narrow = 0;
  client.subscribe(std::string("a/1"), [&](const std::string &, const std::string &) { narrow++; });
  client.connect_for_test();
  ASSERT_EQ(client.sent_subscribes.size(), 15u);  // a/1's waits for room in the pool
  client.deliver_for_test("a/1", "v");
  EXPECT_EQ(wide, 1);
  EXPECT_EQ(narrow, 1);
}

// The broker echoes a message only on a topic it was asked to send: a subscription whose
// SUBSCRIBE still waits for room in the pool hears nothing of it.
TEST(MqttStandIn, NoEchoOnASubscriptionNotSentYet) {
  name_the_node();
  mqtt::MQTTClientComponent client;
  client.connect_for_test();
  for (int i = 0; i < 15; i++)
    client.subscribe("t/" + std::to_string(i), [](const std::string &, const std::string &) {});
  int heard = 0;
  client.subscribe(std::string("probe"), [&](const std::string &, const std::string &) { heard++; });
  ASSERT_EQ(client.sent_subscribes.size(), 15u);
  client.publish("probe", "1");
  EXPECT_EQ(client.deliver_echoes_for_test(), 0u);
  client.settle_subscriptions_for_test();
  client.publish("probe", "2");
  EXPECT_EQ(client.deliver_echoes_for_test(), 1u);
  EXPECT_EQ(heard, 1);
}

}  // namespace esphome::mqtt_config::testing
