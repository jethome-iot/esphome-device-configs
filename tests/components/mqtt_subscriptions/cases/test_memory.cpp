#include <atomic>
#include "common.h"

// ASan's hooks: every block the process takes, and the size of every block it gives back.
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
                                                         void (*free_hook)(const volatile void *));
extern "C" size_t __sanitizer_get_allocated_size(const volatile void *p);

namespace esphome::mqtt_subscriptions::testing {

namespace {
std::atomic<bool> counting{false};
std::atomic<long> live{0};
std::atomic<long> peak{0};
void on_malloc(const volatile void *, size_t size) {
  if (!counting.load())
    return;
  const long now = live.fetch_add(static_cast<long>(size)) + static_cast<long>(size);
  long seen = peak.load();
  while (now > seen && !peak.compare_exchange_weak(seen, now)) {
  }
}
void on_free(const volatile void *p) {
  if (counting.load() && p != nullptr)
    live.fetch_sub(static_cast<long>(__sanitizer_get_allocated_size(p)));
}
// Once per process: each install chains another pair, and every block would count twice.
bool hooked() {
  static const bool done = __sanitizer_install_malloc_and_free_hooks(on_malloc, on_free) != 0;
  return done;
}

// A file of about `size` bytes in four slots whose names fill it, as a hand-made file may hold.
std::string file_of(size_t size) {
  const size_t each = size / 4 > 120 ? size / 4 - 120 : 1;
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 1; i <= 4; i++) {
    if (i > 1)
      text += ",";
    text += R"({"slot":)" + std::to_string(i) + R"(,"enabled":false,"name":")" + std::string(each, 'n') +
            R"(","topic":"t)" + std::to_string(i) + R"(","kind":"text_sensor"})";
  }
  return text + "]}";
}
}  // namespace

class MemoryTest : public SlotsTest {};

// What a save's write really takes, from its room check on, never passes what the check asked
// for: measured with the document in internal RAM, as on a board without PSRAM.
TEST_F(MemoryTest, TheWriteRoomCoversWhatAWriteTakes) {
  ASSERT_TRUE(hooked());
  for (size_t size : {300u, 2000u, 8000u, 16000u}) {
    this->plant_text(file_of(size));
    const size_t file_size = read_text(this->file()).size();
    TestSubscriptions &s = this->boot();
    long at_check = 0;
    // The last look at the heap before the write is its room check: what follows is the write's.
    s.on_heap = [&at_check]() {
      at_check = live.load();
      peak.store(at_check);
    };
    live.store(0);
    peak.store(0);
    counting.store(true);
    const Answer answer = this->post(R"({"slot":4,"enabled":true,"name":"W","topic":"w","kind":"sensor"})");
    counting.store(false);
    s.on_heap = nullptr;
    ASSERT_EQ(answer.result, MqttSubscriptions::Result::OK) << file_size;
    // The estimate post() checks: the file it read and one slot at its longest.
    const size_t need = s.write_need_(file_size + 1024, false);
    EXPECT_LE(peak.load() - at_check, static_cast<long>(need)) << file_size;
  }
}

}  // namespace esphome::mqtt_subscriptions::testing
