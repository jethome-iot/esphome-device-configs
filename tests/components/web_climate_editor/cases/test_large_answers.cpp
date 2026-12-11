#include "common.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <string>

// list and status grow with the thermostats and with what their names and entity ids escape to:
// they leave in chunks, and nothing on the way takes a block the size of the answer, which a
// std::string of it did (#399). The host's pool holds three thermostats, so the answers here are
// a few KB, not the 15-27 KB eight thermostats reach; what is checked is that no block grows
// with them.

namespace esphome::web_climate_editor::testing {

// A heap that refuses everything, as one does when list or status do not fit.
class RefusingAllocator : public ArduinoJson::Allocator {
 public:
  void *allocate(size_t /*size*/) override { return nullptr; }
  void deallocate(void * /*ptr*/) override {}
  void *reallocate(void * /*ptr*/, size_t /*size*/) override { return nullptr; }
};

class AnsweringEditor : public WebClimateEditor {
 public:
  using WebClimateEditor::WebClimateEditor;
  using WebClimateEditor::answer_doc_;
};

// A document the heap cut short is not sent: the answer is the 503 envelope, whole, as a literal,
// since the heap that just refused is not asked for the string and the document an error would take.
TEST_F(Editor, AnAnswerTheHeapCutShortIsALiteral503) {
  RefusingAllocator refusing;
  JsonDocument doc(&refusing);
  doc["success"] = true;
  ASSERT_TRUE(doc.overflowed());
  AnsweringEditor editor(&this->base, &hub());
  AsyncWebServerRequest request(HTTP_GET, "/climate-editor/api/list");
  editor.answer_doc_(&request, true, 200, "", doc);
  EXPECT_EQ(request.response_code, 503);
  EXPECT_EQ(request.response_body, R"({"success":false,"error":"Device is low on memory; try again"})");
}

}  // namespace esphome::web_climate_editor::testing

#if defined(__SANITIZE_ADDRESS__)
// The host toolchain has no sanitizer/allocator_interface.h.
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*)(const volatile void *, size_t),
                                                         void (*)(const volatile void *));

namespace esphome::web_climate_editor::testing {

namespace {

std::atomic<bool> probing{false};
std::atomic<size_t> largest_block{0};
void on_malloc(const volatile void * /*ptr*/, size_t size) {
  if (!probing.load(std::memory_order_relaxed) || AsyncResponseStream::recording_for_test > 0)
    return;
  size_t seen = largest_block.load(std::memory_order_relaxed);
  while (size > seen && !largest_block.compare_exchange_weak(seen, size)) {
  }
}
void on_free(const volatile void * /*ptr*/) {}

// 120 characters, the most an entity id may have, all NUL but the last: each leaves as \u0000.
std::string nul_id(char last) { return std::string(119, '\0') + last; }

std::string escaped(const std::string &text) {
  std::string out;
  for (char c : text)
    out += c == '\0' ? std::string("\\u0000") : std::string(1, c);
  return out;
}

// A thermostat whose name is 48 characters, the most a name may have, 47 of them two bytes long,
// and whose sensor and relays are named by such ids: none of them is on the device, so it waits.
std::string wide_thermostat(char n) {
  std::string name;
  for (int i = 0; i < 47; i++)
    name += "ж";
  name += n;
  return R"({"name":")" + name + R"(","kind":"pid","sensor_id":")" + escaped(nul_id(n)) + R"(","heat":{"relay_id":")" +
         escaped(nul_id(static_cast<char>(n + 10))) + R"("},"cool":{"relay_id":")" +
         escaped(nul_id(static_cast<char>(n + 20))) + R"("},"mode":"heat","setpoint":22})";
}

}  // namespace

class LargeAnswers : public Editor {
 protected:
  // The largest block `run` takes. Not a template: the hooks are installed once, and each
  // installed pair would see every block again.
  void probe(const std::function<void()> &run) {
    static const bool hooked = __sanitizer_install_malloc_and_free_hooks(on_malloc, on_free) != 0;
    ASSERT_TRUE(hooked);
    largest_block.store(0);
    probing.store(true);
    run();
    probing.store(false);
  }

  // Through the server as call() does, without the copy and the parse it makes afterwards.
  void fetch(AsyncWebServerRequest &request) {
    request.set_header("Host", HOST);
    bool claimed = false;
    this->probe([&]() { claimed = this->base.get_server()->dispatch(request); });
    ASSERT_TRUE(claimed);
  }

  void make_thermostats() {
    for (char n : {'a', 'b', 'c'}) {
      Reply reply = this->post("save", wide_thermostat(n));
      ASSERT_EQ(reply.code, 200) << n << ": " << reply.body;
    }
  }

  // In chunks no larger than the editor's buffer.
  static void expect_chunked(const AsyncWebServerRequest &request) {
    ASSERT_EQ(request.response_code, 200);
    EXPECT_LE(request.response_largest_print, 512u);
    EXPECT_GE(request.response_prints, (request.response_body.size() + 511) / 512u);
    JsonDocument answer;
    ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
    EXPECT_EQ(answer["controllers"].size(), 3u);
  }
};

TEST_F(LargeAnswers, ListLeavesInChunksWithNoBlockOfItsSize) {
  this->make_thermostats();
  AsyncWebServerRequest request(HTTP_GET, "/climate-editor/api/list");
  this->fetch(request);
  std::printf("GET list, 3 wide thermostats: %zu bytes in %zu chunks; largest block %zu\n",
              request.response_body.size(), request.response_prints, largest_block.load());
  expect_chunked(request);
  // Past the 4 KB a document's pool takes: a string of it would have been the largest block.
  ASSERT_GT(request.response_body.size(), 8192u);
  EXPECT_LT(largest_block.load(), request.response_body.size() / 2);
}

// A few KB here, under the document's pool, so only the chunks tell it from a string.
TEST_F(LargeAnswers, StatusLeavesInChunks) {
  this->make_thermostats();
  AsyncWebServerRequest request(HTTP_GET, "/climate-editor/api/status");
  this->fetch(request);
  std::printf("GET status, 3 wide thermostats: %zu bytes in %zu chunks; largest block %zu\n",
              request.response_body.size(), request.response_prints, largest_block.load());
  expect_chunked(request);
}

// The body is taken in one block of its size as its first chunk lands. Grown a chunk at a time, a
// string of 8 KiB needed a block of 11 681 bytes in web_server_idf's full chunks of 1 460, while
// the one of 5 841 before it was still held.
TEST_F(LargeAnswers, ABodyIsTakenInOneBlockOfItsSize) {
  const std::string living_room = LIVING_ROOM;
  std::string body = living_room + std::string(8192 - living_room.size(), ' ');
  AsyncWebServerRequest request(HTTP_POST, "/climate-editor/api/save", body);
  request.set_header("Host", HOST);
  this->probe([&]() {
    for (size_t index = 0; index < body.size(); index += 1460) {
      const size_t len = std::min<size_t>(1460, body.size() - index);
      this->editor->handleBody(&request, reinterpret_cast<uint8_t *>(&body[index]), len, index, body.size());
    }
  });
  std::printf("POST save, a %zu-byte body taken in chunks of 1460: largest block %zu\n", body.size(),
              largest_block.load());
  EXPECT_EQ(largest_block.load(), body.size());
  this->editor->handleRequest(&request);
  EXPECT_EQ(request.response_code, 200) << request.response_body;
}

}  // namespace esphome::web_climate_editor::testing
#endif
