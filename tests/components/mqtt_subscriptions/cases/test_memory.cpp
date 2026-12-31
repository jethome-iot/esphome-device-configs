#include <atomic>
#include <functional>
#include <vector>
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
// Blocks of exactly `watched` bytes taken while counting.
std::atomic<size_t> watched{0};
std::atomic<int> watched_blocks{0};
void on_malloc(const volatile void *, size_t size) {
  if (!counting.load())
    return;
  if (size == watched.load())
    watched_blocks.fetch_add(1);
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

// `count` disabled slots with every string at its limit, slot `count` left empty when `last_free`:
// the largest file a read keeps. `fill` gives each slot's own character: equal strings share one
// copy in the document, as ArduinoJson pools them, so a hand-made file of distinct ones takes more.
std::string file_of(int count, bool last_free, const std::function<char(int)> &fill) {
  const int used = last_free ? count - 1 : count;
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 1; i <= used; i++) {
    const char c = fill(i);
    if (i > 1)
      text += ",";
    text += R"({"slot":)" + std::to_string(i) + R"(,"enabled":false,"name":")" + std::string(SLOT_NAME_MAX, c) +
            R"(","topic":")" + std::string(TOPIC_MAX, c) + R"(","json_path":")" + std::string(JSON_PATH_MAX, c) +
            R"(","kind":"binary_sensor","payload_on":")" + std::string(PAYLOAD_STATE_MAX - 1, c) +
            R"(1","payload_off":")" + std::string(PAYLOAD_STATE_MAX - 1, c) + R"(0"})";
  }
  return text + "]}";
}
// `count` slots whose name and topic, at their limits, are \u0000 escapes: six bytes of text a
// character, the heaviest file whose strings a read keeps, and one a save rewrites larger still.
std::string nul_file(int count) {
  std::string nuls;
  for (size_t i = 0; i < TOPIC_MAX; i++)
    nuls += "\\u0000";
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 1; i <= count; i++)
    text += (i > 1 ? "," : "") + std::string(R"({"slot":)") + std::to_string(i) + R"(,"name":")" +
            nuls.substr(0, 6 * SLOT_NAME_MAX) + R"(","topic":")" + nuls + R"("})";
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
  return R"({"slot":)" + std::to_string(slot) + R"(,"enabled":true,"name":")" + std::string(SLOT_NAME_MAX, 'L') +
         R"(","topic":")" + std::string(TOPIC_MAX, 'T') + R"(","json_path":")" + std::string(JSON_PATH_MAX, 'p') +
         R"(","kind":"binary_sensor","payload_on":")" + std::string(PAYLOAD_STATE_MAX, 'O') + R"(","payload_off":")" +
         std::string(PAYLOAD_STATE_MAX, 'F') + R"("})";
}
}  // namespace

class MemoryTest : public SlotsTest {
 protected:
  // What the save's write took from its room check on: the second look at the heap is that check,
  // after the read's, and what follows is the write's.
  long measure(TestSubscriptions &s, const std::string &body, MqttSubscriptions::Result &result) {
    long at_check = 0;
    size_t looks = 0;
    s.on_heap = [&at_check, &looks]() {
      if (++looks != 2)
        return;
      at_check = live.load();
      peak.store(at_check);
    };
    live.store(0);
    peak.store(0);
    counting.store(true);
    result = this->post(body).result;
    counting.store(false);
    s.on_heap = nullptr;
    // The read's room check, the write's and the one right before its text: another one before the
    // write's would start the window early.
    EXPECT_EQ(looks, 3u);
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
    const size_t need = s.write_need_(file_size + SLOT_TEXT_MAX, false);
    EXPECT_LE(took, static_cast<long>(need)) << what << " " << file_size;
    // The write builds its text in one block: less means the hooks counted nothing.
    EXPECT_GE(took, static_cast<long>(read_text(this->file()).size())) << what << " " << file_size;
  }
  long answer_peak(const std::vector<std::string> &kinds);
};

TEST_F(MemoryTest, TheWriteRoomCoversWhatAWriteTakes) {
  ASSERT_TRUE(hooked());
  const auto same = [](int) { return 'n'; };
  // Digits and the signs after them: no letter, so no name a case-blind compare takes for another.
  const auto own = [](int i) { return static_cast<char>('0' + i); };
  // Raw backspaces, which a hand-made file may hold and the rewrite escapes to two characters.
  const auto raw = [](int) { return '\b'; };
  const std::string small = R"({"slot":4,"enabled":true,"name":"W","topic":"w","kind":"sensor"})";
  for (int count : {4, 16}) {
    this->check(file_of(count, false, same), count, small, "equal");
    this->check(file_of(count, true, own), count, longest_slot(count), "distinct");
    this->check(file_of(count, true, raw), count, longest_slot(count), "escaped");
  }
  this->check(minimal_file(), 16, small, "minimal");
  // Past the stream's buffer, where the document's share is what the write needs most.
  this->check(nul_file(12), 16, R"({"slot":13,"enabled":true,"name":"W","topic":"w","kind":"sensor"})", "escapes");
}

// The answer's document never takes more than room_to_answer() counts for it. Every slot has
// each string at its longest and its own, as equal strings share one copy: running under its boot
// name, saved under another, its last message read as an error, a text slot's value at its longest.
// The host's slots and pool pages are twice and four times the device's, so what fits here fits
// there.
long MemoryTest::answer_peak(const std::vector<std::string> &kinds) {
  const auto entry = [](int slot, const std::string &kind, char c) {
    std::string text = R"({"slot":)" + std::to_string(slot) + R"(,"enabled":true,"name":")" +
                       std::string(SLOT_NAME_MAX, c) + R"(","topic":")" + std::string(TOPIC_MAX, c) + R"(","kind":")" +
                       kind + R"(","json_path":")" + std::string(JSON_PATH_MAX, c) + R"(")";
    if (kind == "binary_sensor")
      text += R"(,"payload_on":")" + std::string(PAYLOAD_STATE_MAX - 1, c) + R"(1","payload_off":")" +
              std::string(PAYLOAD_STATE_MAX - 1, c) + R"(0")";
    return text + "}";
  };
  const int count = static_cast<int>(kinds.size());
  std::string text = R"({"version":1,"slots":[)";
  for (int i = 1; i <= count; i++)
    text += (i > 1 ? "," : "") + entry(i, kinds[i - 1], static_cast<char>('a' + i));
  this->plant_text(text + "]}");
  this->boot([count](TestSubscriptions &s) { s.set_max_slots(count); });
  this->online();
  for (int i = 1; i <= count; i++) {
    const std::string &kind = kinds[i - 1];
    const char c = static_cast<char>('a' + i);
    const std::string value = kind == "text_sensor"     ? '"' + std::string(300, 'n' + i) + '"'
                              : kind == "binary_sensor" ? '"' + std::string(PAYLOAD_STATE_MAX - 1, c) + "1\""
                                                        : std::string("12345.678");
    this->deliver(std::string(TOPIC_MAX, c), R"({")" + std::string(JSON_PATH_MAX, c) + R"(":)" + value + "}");
    this->deliver(std::string(TOPIC_MAX, c), R"({"x":")" + std::string(200, '0' + i) + R"("})");
    EXPECT_EQ(this->post(entry(i, kind, static_cast<char>('A' + i))).result, MqttSubscriptions::Result::OK);
  }
  this->get();  // the look that follows a save
  live.store(0);
  peak.store(0);
  counting.store(true);
  const JsonDocument doc = this->get();
  counting.store(false);
  for (int i = 0; i < count; i++) {
    JsonVariantConst slot = doc["slots"][i];
    EXPECT_EQ(slot["status"]["state"], "error") << i + 1;
    EXPECT_EQ(slot["status"]["raw"].as<std::string>().size(), RAW_MAX) << i + 1;
    if (kinds[i] == "text_sensor")
      EXPECT_EQ(slot["status"]["value"].as<std::string>().size(), TEXT_MAX) << i + 1;
    EXPECT_TRUE(slot["pending"].as<bool>()) << i + 1;
    EXPECT_NE(slot["entity"]["name"], slot["name"]) << i + 1;
  }
  // The document holds at least every value: less means the hooks counted nothing.
  EXPECT_GT(peak.load(), static_cast<long>(count * TEXT_MAX));
  return peak.load();
}

// One slot: the document's first pool page is most of it.
TEST_F(MemoryTest, TheAnswerRoomCoversOneSlotsAnswer) {
  ASSERT_TRUE(hooked());
  const long took = this->answer_peak({"text_sensor"});  // boots the component the next line asks
  EXPECT_LE(took, static_cast<long>(this->subs->answer_document_()));
}

// As many slots as a device has, every one a text one, the kind whose answer is the longest.
TEST_F(MemoryTest, TheAnswerRoomCoversSixteenSlotsAnswer) {
  ASSERT_TRUE(hooked());
  const long took = this->answer_peak(std::vector<std::string>(16, "text_sensor"));
  EXPECT_LE(took, static_cast<long>(this->subs->answer_document_()));
}

// A text slot's value goes into the answer's document from where it is kept: a std::string copy of
// it on the way would take a block nothing checked for.
TEST_F(MemoryTest, ATextValueIsNotCopiedOnItsWayIntoTheAnswer) {
  ASSERT_TRUE(hooked());
  this->plant({slot_of("T", "t", SlotKind::TEXT_SENSOR)});
  this->boot();
  this->online();
  std::string value = std::string(TEXT_MAX, 'v');
  value[1] = '\0';  // a C string would end here
  this->deliver("t", value);
  watched.store(TEXT_MAX + 1);
  watched_blocks.store(0);
  counting.store(true);
  const JsonDocument doc = this->get();
  counting.store(false);
  watched.store(0);
  EXPECT_EQ(watched_blocks.load(), 0);
  EXPECT_EQ(doc["slots"][0]["status"]["value"].as<std::string>(), value);
}

// A file written by hand can be nothing but values as short as JSON allows, each with a slot of its
// own in the parsed document: the read's room covers that too, the document in internal RAM as on a
// board without PSRAM.
TEST_F(MemoryTest, TheReadRoomCoversADenseFile) {
  ASSERT_TRUE(hooked());
  TestSubscriptions &s = this->boot();
  std::string text = R"({"version":1,"slots":[0)";
  while (text.size() < FILE_MAX - 4)
    text += ",0";
  text += "]}";
  this->plant_text(text);
  const size_t before = s.reads;
  live.store(0);
  peak.store(0);
  counting.store(true);
  this->get();  // its look reads the file
  counting.store(false);
  EXPECT_EQ(s.reads, before + 1);
  // Four times the text and more: past what the read counted when it took the document for about
  // twice the text.
  EXPECT_GT(peak.load(), static_cast<long>(4 * text.size()));
  EXPECT_LE(peak.load(), static_cast<long>(s.read_need_(text.size(), false)));
}

// A file written by hand can hold a string as long as itself where a slot's field or kind goes, as
// a key, or as the spaces around a name. None of it is copied into a std::string, which would take
// a block of its length and one more, on the loop task where a failed allocation aborts: the entry
// goes while the string still lies in the parsed document, a key is compared there, a field the
// kind does not keep is not read, and a name is copied trimmed.
TEST_F(MemoryTest, AStringPastASavesLimitsIsNeverCopied) {
  ASSERT_TRUE(hooked());
  const size_t length = 12000;
  const std::string text = std::string(length, 'x');
  // Each entry, and whether it stays: a long key, an unused field or a name that trims short do.
  const std::vector<std::pair<std::string, bool>> cases = {
      {R"({"slot":1,"enabled":true,"name":")" + text + R"(","topic":"t","kind":"sensor"})", false},
      {R"({"slot":1,"enabled":true,"name":"N","topic":"t","kind":")" + text + R"("})", false},
      {R"({"slot":1,"enabled":true,"name":"N","topic":"t","kind":"sensor",")" + text + R"(":1})", true},
      {R"({"slot":1,"enabled":true,"name":"N","topic":"t","unit":")" + text + R"(","kind":"text_sensor"})", true},
      {R"({"slot":1,"enabled":true,"name":")" + std::string(length - 1, ' ') + R"(N","topic":"t","kind":"sensor"})",
       true},
  };
  for (const auto &[entry, stays] : cases) {
    this->plant_text(R"({"version":1,"slots":[)" + entry + "]}");
    watched.store(length + 1);
    watched_blocks.store(0);
    counting.store(true);
    this->boot();
    counting.store(false);
    watched.store(0);
    EXPECT_EQ(watched_blocks.load(), 0);
    EXPECT_EQ(this->get()["slots"][0]["topic"].as<std::string>().empty(), !stays);
  }
}

// A save's body runs to 4 KiB, and post() reads it before any room check: no string of it is
// copied whole, whatever the save answers.
TEST_F(MemoryTest, ABodysStringIsNeverCopiedWhole) {
  ASSERT_TRUE(hooked());
  const size_t length = 3000;
  const std::string text = std::string(length, 'x');
  const std::string head = R"({"slot":1,"enabled":true,)";
  const std::vector<std::pair<std::string, std::string>> cases = {
      {head + R"("name":")" + text + R"(","topic":"t","kind":"sensor"})", "'name' is over 32 bytes"},
      {head + R"("name":")" + std::string(length - 1, ' ') + R"(N","topic":"t","kind":"sensor"})", ""},
      {head + R"("name":"N","topic":")" + text + R"(","kind":"sensor"})", "'topic' is over 128 bytes"},
      {head + R"("name":"N","topic":"t","json_path":")" + text + R"(","kind":"sensor"})",
       "'json_path' is over 64 bytes"},
      {head + R"("name":"N","topic":"t","unit":")" + text + R"(","kind":"text_sensor"})", ""},
      {head + R"("name":"N","topic":"t","payload_on":")" + text + R"(","kind":"binary_sensor"})",
       "'payload_on' must be 1 to 32 bytes"},
      {head + R"("name":"N","topic":"t","kind":"sensor",")" + text + R"(":1})",
       "A key over 64 bytes is not a slot field"},
      {R"({"slot":1,"action":")" + text + R"("})", "'action' must be 'clear'"},
  };
  this->boot();
  for (const auto &[body, message] : cases) {
    SCOPED_TRACE(message);
    watched.store(length + 1);
    watched_blocks.store(0);
    counting.store(true);
    const Answer answer = this->post(body);
    counting.store(false);
    watched.store(0);
    EXPECT_EQ(watched_blocks.load(), 0);
    if (message.empty()) {
      EXPECT_EQ(answer.result, MqttSubscriptions::Result::OK);
    } else {
      EXPECT_EQ(answer.message, message);
    }
  }
}

}  // namespace esphome::mqtt_subscriptions::testing
