// How the copy of components/mqtt keeps an inbound event's topic and data (InboundText) and queues
// the event for the main loop (queue_inbound): one block of the event's size, kept for the next
// event; no room answered instead of an abort; a message that found none still queued, as one the
// loop passes over, and counted as dropped.

#include <gtest/gtest.h>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <vector>
#include "esphome/core/event_pool.h"
#include "esphome/core/helpers.h"
#include "esphome/core/lock_free_queue.h"
#include "mqtt_inbound.h"

namespace esphome::mqtt::testing {
namespace {

// What the text asks of its allocator, and whether the next allocation fails
struct Ledger {
  std::vector<size_t> allocated;
  std::vector<size_t> freed;
  bool refuse{false};
};
Ledger ledger;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

struct CountingAllocator {
  char *allocate(size_t n) {
    if (ledger.refuse)
      return nullptr;
    ledger.allocated.push_back(n);
    return static_cast<char *>(std::malloc(n));
  }
  void deallocate(char *p, size_t n) {
    ledger.freed.push_back(n);
    std::free(p);
  }
};

using Text = InboundText<CountingAllocator>;

std::string topic_of(const Text &text) { return std::string(text.topic(), text.topic_len()); }
std::string data_of(const Text &text) { return std::string(text.data(), text.data_len()); }

class Inbound : public ::testing::Test {
 protected:
  void SetUp() override { ledger = Ledger{}; }
};

TEST(InboundAllocator, IsRamAllocatorUnlessATestPicksAnother) {
  // RAMAllocator<char> takes PSRAM first and internal RAM when there is none; on the host it is
  // malloc, so what this checks here is the copy itself
  static_assert(std::is_same_v<InboundText<>, InboundText<RAMAllocator<char>>>);
  InboundText<> text;
  const std::string data(2000, 'x');
  ASSERT_TRUE(text.assign("a/b", 3, data.data(), data.size()));
  EXPECT_EQ(std::string(text.topic(), text.topic_len()), "a/b");
  EXPECT_EQ(std::string(text.data(), text.data_len()), data);
}

TEST_F(Inbound, ASubackFitsInlineAndAllocatesNothing) {
  Text text;
  const char code = 0;
  ASSERT_TRUE(text.assign(nullptr, 0, &code, 1));
  EXPECT_EQ(text.topic_len(), 0u);
  EXPECT_STREQ(text.topic(), "");
  ASSERT_EQ(text.data_len(), 1u);
  EXPECT_EQ(text.data()[0], 0);
  EXPECT_TRUE(ledger.allocated.empty());
}

TEST_F(Inbound, AMissingTopicOrDataReadsAsEmptyWhateverTheLength) {
  Text text;
  ASSERT_TRUE(text.assign(nullptr, 5, nullptr, 7));
  EXPECT_EQ(text.topic_len(), 0u);
  EXPECT_EQ(text.data_len(), 0u);
  EXPECT_TRUE(ledger.allocated.empty());
}

TEST_F(Inbound, AMessageTakesOneBlockOfItsSize) {
  Text text;
  const std::string data(1980, 'v');
  ASSERT_TRUE(text.assign("jxd/burst/01", 12, data.data(), data.size()));
  EXPECT_EQ(ledger.allocated, std::vector<size_t>{12 + 1 + 1980});
  EXPECT_EQ(topic_of(text), "jxd/burst/01");
  EXPECT_EQ(text.topic()[12], '\0');
  EXPECT_EQ(data_of(text), data);
}

TEST_F(Inbound, TheBlockServesTheNextMessageThatFitsAndGrowsForOneThatDoesNot) {
  Text text;
  const std::string big(1000, 'b');
  const std::string small(100, 's');
  const std::string bigger(1500, 'B');
  ASSERT_TRUE(text.assign("t", 1, big.data(), big.size()));
  text.clear();
  ASSERT_TRUE(text.assign("t", 1, small.data(), small.size()));
  EXPECT_EQ(ledger.allocated, std::vector<size_t>{1002});
  EXPECT_EQ(data_of(text), small);
  ASSERT_TRUE(text.assign("t", 1, bigger.data(), bigger.size()));
  EXPECT_EQ(ledger.allocated, (std::vector<size_t>{1002, 1502}));
  EXPECT_EQ(ledger.freed, std::vector<size_t>{1002});
  EXPECT_EQ(data_of(text), bigger);
}

TEST_F(Inbound, NoRoomIsAnsweredAndLeavesTheTextEmpty) {
  Text text;
  const std::string data(500, 'd');
  ledger.refuse = true;
  EXPECT_FALSE(text.assign("t/1", 3, data.data(), data.size()));
  EXPECT_EQ(text.topic_len(), 0u);
  EXPECT_EQ(text.data_len(), 0u);
  EXPECT_STREQ(text.topic(), "");
  ledger.refuse = false;
  ASSERT_TRUE(text.assign("t/1", 3, data.data(), data.size()));
  EXPECT_EQ(data_of(text), data);
}

TEST_F(Inbound, NoRoomForALargerMessageKeepsTheBlockForTheNextThatFits) {
  Text text;
  const std::string first(300, 'a');
  const std::string second(600, 'b');
  const std::string third(200, 'c');
  ASSERT_TRUE(text.assign("t", 1, first.data(), first.size()));
  ledger.refuse = true;
  EXPECT_FALSE(text.assign("t", 1, second.data(), second.size()));
  ASSERT_TRUE(text.assign("t", 1, third.data(), third.size()));
  EXPECT_EQ(data_of(text), third);
  EXPECT_EQ(ledger.allocated, std::vector<size_t>{302});
  EXPECT_TRUE(ledger.freed.empty());
}

TEST_F(Inbound, TheBlockGoesWithTheText) {
  {
    Text text;
    const std::string data(100, 'x');
    ASSERT_TRUE(text.assign("t", 1, data.data(), data.size()));
  }
  EXPECT_EQ(ledger.freed, std::vector<size_t>{102});
}

// Stands in for the backend's Event: fill() reports whether its copy found room
struct FakeEvent {
  bool readable{true};
  void release() { this->readable = true; }
};
using Pool = EventPool<FakeEvent, 3>;
using Queue = LockFreeQueue<FakeEvent, 4>;

void drain(Pool &pool, Queue &queue) {
  while (FakeEvent *event = queue.pop())
    pool.release(event);
}

TEST(QueueInbound, AnEventIsQueuedAndNotCounted) {
  Pool pool;
  Queue queue;
  EXPECT_TRUE(queue_inbound<FakeEvent>(pool, queue, [](FakeEvent &) { return true; }));
  FakeEvent *event = queue.pop();
  ASSERT_NE(event, nullptr);
  EXPECT_TRUE(event->readable);
  EXPECT_EQ(queue.get_and_reset_dropped_count(), uint16_t{0});
  pool.release(event);
}

TEST(QueueInbound, AMessageWithNoRoomIsStillQueuedAndCountedAsDropped) {
  Pool pool;
  Queue queue;
  EXPECT_TRUE(queue_inbound<FakeEvent>(pool, queue, [](FakeEvent &event) {
    event.readable = false;
    return false;
  }));
  FakeEvent *event = queue.pop();
  ASSERT_NE(event, nullptr);
  EXPECT_FALSE(event->readable);
  EXPECT_EQ(queue.get_and_reset_dropped_count(), uint16_t{1});
  // The loop's side gives it back, so the producer never touches the free list
  pool.release(event);
  EXPECT_TRUE(queue_inbound<FakeEvent>(pool, queue, [](FakeEvent &) { return true; }));
  EXPECT_EQ(queue.get_and_reset_dropped_count(), uint16_t{0});
  drain(pool, queue);
}

TEST(QueueInbound, AnEmptyPoolDropsTheEventAndCountsIt) {
  Pool pool;
  Queue queue;
  for (int i = 0; i < 3; i++)
    EXPECT_TRUE(queue_inbound<FakeEvent>(pool, queue, [](FakeEvent &) { return true; }));
  bool filled = false;
  EXPECT_FALSE(queue_inbound<FakeEvent>(pool, queue, [&filled](FakeEvent &) { return filled = true; }));
  EXPECT_FALSE(filled);
  EXPECT_EQ(queue.get_and_reset_dropped_count(), uint16_t{1});
  drain(pool, queue);
}

}  // namespace
}  // namespace esphome::mqtt::testing
