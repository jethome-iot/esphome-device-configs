#include <atomic>
#include <functional>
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

// A file of about `size` bytes in `count` disabled slots, slot `count` left empty when `last_free`.
// `fill` gives each slot's own character: equal strings share one copy in the document, as
// ArduinoJson pools them, so a hand-made file of distinct ones takes more.
std::string file_of(size_t size, int count, bool last_free, const std::function<char(int)> &fill) {
  const int used = last_free ? count - 1 : count;
  const size_t each = size / used > 120 ? size / used - 120 : 1;
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 1; i <= used; i++) {
    if (i > 1)
      text += ",";
    text += R"({"slot":)" + std::to_string(i) + R"(,"enabled":false,"name":")" + std::string(each, fill(i)) +
            R"(","topic":"t)" + std::to_string(i) + R"(","kind":"text_sensor"})";
  }
  return text + "]}";
}
// Sixteen entries with only what a slot needs: a rewrite adds every other field to each.
std::string minimal_file() {
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 1; i <= 16; i++)
    text += (i > 1 ? "," : "") + std::string(R"({"slot":)") + std::to_string(i) + R"(,"enabled":false,"name":"S)" +
            std::to_string(i) + R"(","topic":"t","kind":"sensor"})";
  return text + "]}";
}
// One slot with every field at its limit.
std::string longest_slot(int slot) {
  return R"({"slot":)" + std::to_string(slot) + R"(,"enabled":true,"name":")" + std::string(32, 'L') +
         R"(","topic":")" + std::string(128, 'T') + R"(","json_path":")" + std::string(64, 'p') +
         R"(","kind":"binary_sensor","payload_on":")" + std::string(32, 'O') + R"(","payload_off":")" +
         std::string(32, 'F') + R"("})";
}
}  // namespace

class MemoryTest : public SlotsTest {
 protected:
  // What the save's write took from its room check on: the last look at the heap before the
  // write is its room check, and what follows is the write's.
  long measure(TestSubscriptions &s, const std::string &body, MqttSubscriptions::Result &result) {
    long at_check = 0;
    s.on_heap = [&at_check]() {
      at_check = live.load();
      peak.store(at_check);
    };
    live.store(0);
    peak.store(0);
    counting.store(true);
    result = this->post(body).result;
    counting.store(false);
    s.on_heap = nullptr;
    return peak.load() - at_check;
  }
  // A save into `text`'s file never takes more than its room check asked for, with the document
  // in internal RAM as on a board without PSRAM. The estimate is post()'s own: the file it read
  // and one slot at its longest.
  void check(const std::string &text, int max_slots, const std::string &body, const char *what) {
    this->plant_text(text);
    const size_t file_size = read_text(this->file()).size();
    TestSubscriptions &s = this->boot([max_slots](TestSubscriptions &s) { s.set_max_slots(max_slots); });
    MqttSubscriptions::Result result{};
    const long took = this->measure(s, body, result);
    ASSERT_EQ(result, MqttSubscriptions::Result::OK) << what << " " << file_size;
    const size_t need = s.write_need_(file_size + 1024, false);
    EXPECT_LE(took, static_cast<long>(need)) << what << " " << file_size;
  }
};

TEST_F(MemoryTest, TheWriteRoomCoversWhatAWriteTakes) {
  ASSERT_TRUE(hooked());
  const auto same = [](int) { return 'n'; };
  const auto own = [](int i) { return static_cast<char>('a' + i); };
  // Raw backspaces, which a hand-made file may hold and the rewrite escapes to two characters.
  const auto raw = [](int) { return '\b'; };
  const std::string small = R"({"slot":4,"enabled":true,"name":"W","topic":"w","kind":"sensor"})";
  for (size_t size : {300u, 2000u, 8000u, 15000u}) {
    this->check(file_of(size, 4, false, same), 4, small, "equal");
    this->check(file_of(size, 16, true, own), 16, longest_slot(16), "distinct");
  }
  for (size_t size : {2000u, 7000u})
    this->check(file_of(size, 4, true, raw), 4, longest_slot(4), "escaped");
  this->check(minimal_file(), 16, small, "minimal");
}

}  // namespace esphome::mqtt_subscriptions::testing
