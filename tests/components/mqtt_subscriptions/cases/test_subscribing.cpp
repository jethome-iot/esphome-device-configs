#include "common.h"

namespace esphome::mqtt_subscriptions::testing {

// A relay's command topic, which the client subscribes itself on every connect.
static const char *const COMMAND = "mqtt-subscriptions-test/switch/relay_1/command";

static std::vector<std::string> topics(size_t begin, size_t end) {
  std::vector<std::string> out;
  for (size_t i = begin; i < end; i++)
    out.push_back("t" + std::to_string(i));
  return out;
}

// Twelve slots on topics t0…t11, four of each kind, and four command topics of the client's own:
// one entry more than the pool lets out unanswered.
class SubscribingTest : public SlotsTest {
 protected:
  static constexpr size_t SLOTS = 12;
  static constexpr size_t COMMANDS = 4;
  // Each SUBSCRIBE out unanswered keeps room in the pool for the retained messages it brings.
  static constexpr size_t BURST = mqtt::MQTT_EVENT_POOL_SIZE / mqtt::INBOUND_SLOTS_PER_SUBSCRIBE;
  static_assert(SLOTS + COMMANDS == BURST + 1, "the list must be one entry longer than a burst");

  TestSubscriptions &boot_twelve() {
    const SlotKind kinds[] = {SlotKind::SENSOR, SlotKind::BINARY_SENSOR, SlotKind::TEXT_SENSOR};
    std::vector<SlotConfig> slots;
    for (size_t i = 0; i < SLOTS; i++)
      slots.push_back(slot_of(("S" + std::to_string(i)).c_str(), ("t" + std::to_string(i)).c_str(), kinds[i % 3]));
    this->plant(slots);
    TestSubscriptions &s = this->boot([](TestSubscriptions &before) { before.set_max_slots(SLOTS); });
    for (const std::string &command : commands())
      this->client->subscribe(command, [this](const std::string &, const std::string &) { this->commands_heard++; });
    return s;
  }
  static std::vector<std::string> commands() {
    std::vector<std::string> out;
    for (size_t i = 1; i <= COMMANDS; i++)
      out.push_back("mqtt-subscriptions-test/switch/relay_" + std::to_string(i) + "/command");
    return out;
  }

  size_t ours_in_the_list() const {
    size_t count = 0;
    for (const std::string &topic : topics(0, SLOTS))
      count += this->subscriptions_to(topic);
    return count;
  }
  // The client's list in order: ours from setup, then the command topics.
  static std::vector<std::string> everything() {
    std::vector<std::string> all = topics(0, SLOTS);
    for (const std::string &command : commands())
      all.push_back(command);
    return all;
  }

  int commands_heard{0};
};

// The slots join the client's list once, at setup; nothing goes out before a connection.
TEST_F(SubscribingTest, TheSlotsJoinTheClientsListOnceAtSetup) {
  this->boot_twelve();
  EXPECT_EQ(this->ours_in_the_list(), SLOTS);
  for (const std::string &topic : topics(0, SLOTS))
    EXPECT_EQ(this->subscriptions_to(topic), 1u) << topic;
  EXPECT_TRUE(this->client->sent_subscribes.empty());
}

// The client sends the list as the pool has room: a burst unanswered at most, the rest once the
// broker has answered, and each entry once.
TEST_F(SubscribingTest, AConnectSendsTheWholeListAsThePoolHasRoom) {
  this->boot_twelve();
  const std::vector<std::string> all = everything();
  this->deliver("t1", "ON");  // no connection, so no message
  EXPECT_FALSE(this->subs->binary(1)->has_state());
  this->client->connect_for_test();
  EXPECT_EQ(this->client->sent_subscribes, std::vector<std::string>(all.begin(), all.begin() + BURST));
  EXPECT_EQ(this->client->resubscribe_for_test(), 0u);  // nothing answered yet
  // The last entry's SUBSCRIBE has not gone out, so the broker sends nothing on its topic.
  this->deliver(all.back(), "ON");
  EXPECT_EQ(this->commands_heard, 0);

  this->client->answer_subscribes_for_test();
  EXPECT_EQ(this->client->resubscribe_for_test(), 1u);
  EXPECT_EQ(this->client->sent_subscribes, all);
  this->deliver(all.back(), "ON");
  EXPECT_EQ(this->commands_heard, 1);
  this->client->answer_subscribes_for_test();
  EXPECT_EQ(this->client->resubscribe_for_test(), 0u);

  this->deliver("t1", "ON");
  EXPECT_EQ(this->subs->binary(1)->state, true);
}

// Ours stay in the client's list over a disconnect, and every entry goes out again once.
TEST_F(SubscribingTest, AReconnectSendsEveryEntryAgainOnce) {
  this->boot_twelve();
  this->online();
  this->client->drop_for_test(mqtt::MQTTClientDisconnectReason::TCP_DISCONNECTED);
  EXPECT_EQ(this->ours_in_the_list(), SLOTS);
  EXPECT_EQ(this->subscriptions_to(COMMAND), 1u);
  this->deliver("t4", "ON");  // dropped, so no message
  EXPECT_FALSE(this->subs->binary(4)->has_state());

  this->client->sent_subscribes.clear();
  this->client->connect_for_test();
  EXPECT_EQ(this->client->sent_subscribes.size(), BURST);
  this->client->settle_subscriptions_for_test();
  EXPECT_EQ(this->client->sent_subscribes, everything());
  EXPECT_EQ(this->ours_in_the_list(), SLOTS);
  this->deliver("t4", "ON");
  EXPECT_EQ(this->subs->binary(4)->state, true);
  this->deliver(COMMAND, "ON");
  EXPECT_EQ(this->commands_heard, 1);
}

// A slot on a command topic is an entry of its own; the command's entry keeps working.
TEST_F(SubscribingTest, ASlotOnACommandTopicLeavesTheCommandSubscriptionAlone) {
  this->plant({slot_of("Mirror", COMMAND, SlotKind::TEXT_SENSOR)});
  TestSubscriptions &s = this->boot();
  this->client->subscribe(COMMAND, [this](const std::string &, const std::string &) { this->commands_heard++; });
  this->online();
  EXPECT_EQ(this->subscriptions_to(COMMAND), 2u);
  this->deliver(COMMAND, "ON");
  EXPECT_EQ(s.text(0)->state, "ON");
  EXPECT_EQ(this->commands_heard, 1);
  this->client->drop_for_test(mqtt::MQTTClientDisconnectReason::TCP_DISCONNECTED);
  this->online();
  EXPECT_EQ(this->subscriptions_to(COMMAND), 2u);
  this->deliver(COMMAND, "OFF");
  EXPECT_EQ(s.text(0)->state, "OFF");
  EXPECT_EQ(this->commands_heard, 2);
}

TEST_F(SubscribingTest, SuspendedSlotsAreNeverSubscribed) {
  this->plant({slot_of("Outdoor", "t")});
  this->board.rtc = armed_streak(1);
  this->board.panic = true;
  TestSubscriptions &s = this->boot();
  ASSERT_TRUE(s.suspended());
  EXPECT_TRUE(this->client->subscriptions().empty());
  for (int i = 0; i < 2; i++) {
    this->online();
    this->client->drop_for_test(mqtt::MQTTClientDisconnectReason::TCP_DISCONNECTED);
  }
  EXPECT_TRUE(this->client->sent_subscribes.empty());
  EXPECT_TRUE(this->client->subscriptions().empty());
}

}  // namespace esphome::mqtt_subscriptions::testing
