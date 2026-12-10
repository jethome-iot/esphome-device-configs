#include "common.h"
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

// The answers that grow with the rules leave in chunks, and nothing on the way takes a block near
// their size: serialized whole into a std::string, an answer past 15 360 bytes needed one block of
// 30 721 while the string grew, and a failed allocation aborts on the device (#399).

#if defined(__SANITIZE_ADDRESS__)
// The host toolchain has no sanitizer/allocator_interface.h.
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*)(const volatile void *, size_t),
                                                         void (*)(const volatile void *));

namespace esphome::web_automation_editor::testing {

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

// A rule of about 600 bytes: a name and actions that are all different, so no two rules share
// their text.
std::string busy_rule(int n) {
  const std::string tag = std::to_string(n);
  std::string rule =
      R"({"name":"Rule )" + tag +
      R"( with a name long enough to count","enabled":true,"mode":"single","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[)";
  for (int i = 0; i < 8; i++) {
    if (i > 0)
      rule += ",";
    rule += i % 2 == 0 ? R"({"source":"switch","type":"turn_on","object_id":"relay_1"})"
                       : R"({"source":"delay","delay_ms":)" + std::to_string(1000 + n * 10 + i) + "}";
  }
  rule += "]}";
  return rule;
}

}  // namespace

class LargeAnswers : public Editor {
 protected:
  // Through the server as call() does, without the copy and the parse it makes afterwards.
  void fetch(AsyncWebServerRequest &request) {
    static const bool hooked = __sanitizer_install_malloc_and_free_hooks(on_malloc, on_free) != 0;
    ASSERT_TRUE(hooked);
    request.set_header("Host", HOST);
    largest_block.store(0);
    probing.store(true);
    const bool claimed = this->base.get_server()->dispatch(request);
    probing.store(false);
    ASSERT_TRUE(claimed);
  }

  std::vector<uint32_t> make_rules(int count) {
    std::vector<uint32_t> ids;
    for (int i = 0; i < count; i++) {
      ids.push_back(this->create(busy_rule(i).c_str()));
      EXPECT_GT(ids.back(), 0u) << i;
    }
    return ids;
  }

  // The answer arrived in chunks no larger than the editor's buffer, and the largest block taken
  // meanwhile is far below what one string of the answer would have needed.
  static void expect_chunked(const AsyncWebServerRequest &request, size_t past) {
    EXPECT_GT(request.response_body.size(), past);
    EXPECT_LE(request.response_largest_print, 512u);
    EXPECT_GT(request.response_prints, request.response_body.size() / 512u);
    EXPECT_LT(largest_block.load(), 15360u);
  }
};

// About 80 KB of rules: whole, the string would have grown into a 131 073-byte block.
TEST_F(LargeAnswers, ExportLeavesInChunksWithNoBlockOfItsSize) {
  this->make_rules(140);
  AsyncWebServerRequest request(HTTP_GET, "/automation-editor/api/export");
  this->fetch(request);
  ASSERT_EQ(request.response_code, 200);
  std::printf("GET export, 140 rules: %zu bytes in %zu chunks; largest block %zu\n", request.response_body.size(),
              request.response_prints, largest_block.load());
  expect_chunked(request, 61440);

  JsonDocument answer;
  ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
  EXPECT_EQ(answer["version"].as<int>(), 1);
  JsonArray rules = answer["automations"];
  ASSERT_EQ(rules.size(), 140u);
  for (int i = 0; i < 140; i++)
    EXPECT_EQ(rules[i]["actions"][1]["delay_ms"].as<uint32_t>(), 1000u + i * 10 + 1) << i;
}

// A rule deleted while the export walks the list is left out; the others all come.
TEST_F(LargeAnswers, ExportLeavesOutARuleDeletedOnTheWay) {
  const std::vector<uint32_t> ids = this->make_rules(40);
  const uint32_t gone = ids[30];
  const int before = this->engine->jobs;
  // Job 1 takes the ids, job 2 the first rules; the last rules are still to come.
  this->engine->before_job = [this, before, gone](int jobs) {
    if (jobs == before + 2)
      EXPECT_TRUE(this->engine->remove_automation(gone));
  };
  Reply exported = this->get("export");
  this->engine->before_job = nullptr;
  ASSERT_EQ(exported.code, 200);
  JsonArray rules = exported["automations"];
  EXPECT_EQ(rules.size(), 39u);
  for (JsonObject rule : rules)
    EXPECT_NE(rule["id"].as<uint32_t>(), gone);
}

// Once the first chunk is out the status is sent: a batch the loop task never takes ends the
// answer short of valid JSON rather than with a second status.
TEST_F(LargeAnswers, ExportEndsShortWhenTheLoopTaskStopsTakingJobs) {
  this->make_rules(20);
  const int before = this->engine->jobs;
  this->engine->before_job = [this, before](int jobs) { this->engine->loop_busy = jobs >= before + 3; };
  AsyncWebServerRequest request(HTTP_GET, "/automation-editor/api/export");
  this->fetch(request);
  this->engine->before_job = nullptr;
  this->engine->loop_busy = false;
  EXPECT_EQ(request.responses, 1);
  EXPECT_EQ(request.response_code, 200);
  EXPECT_EQ(request.response_body.rfind(R"({"version":1,"automations":[{)", 0), 0u) << request.response_body;
  JsonDocument answer;
  EXPECT_NE(deserializeJson(answer, request.response_body), DeserializationError::Ok);
}

// About 25 KB of rows: whole, the string would have grown into a 30 721-byte block.
TEST_F(LargeAnswers, ListLeavesInChunksWithNoBlockOfItsSize) {
  this->make_rules(140);
  AsyncWebServerRequest request(HTTP_GET, "/automation-editor/api/list");
  this->fetch(request);
  ASSERT_EQ(request.response_code, 200);
  std::printf("GET list, 140 rules: %zu bytes in %zu chunks; largest block %zu\n", request.response_body.size(),
              request.response_prints, largest_block.load());
  expect_chunked(request, 15360);
  JsonDocument answer;
  ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
  EXPECT_EQ(answer["automations"].size(), 140u);
}

// A rule near the 16 KiB a save takes: whole, its answer's string would have needed 30 721 bytes.
TEST_F(LargeAnswers, GetOfALargeRuleLeavesInChunksWithNoBlockOfItsSize) {
  std::string rule =
      R"({"name":"Many steps","enabled":true,"mode":"single","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[)";
  for (int i = 0; i < 270; i++) {
    if (i > 0)
      rule += ",";
    rule += R"({"source":"switch","type":"turn_on","object_id":"relay_1"})";
  }
  rule += "]}";
  ASSERT_LE(rule.size(), 16384u);
  const uint32_t id = this->create(rule.c_str());
  ASSERT_GT(id, 0u);
  AsyncWebServerRequest request(HTTP_GET, "/automation-editor/api/get?id=" + std::to_string(id));
  this->fetch(request);
  ASSERT_EQ(request.response_code, 200);
  std::printf("GET get, 270 actions: %zu bytes in %zu chunks; largest block %zu\n", request.response_body.size(),
              request.response_prints, largest_block.load());
  expect_chunked(request, 15360);
  JsonDocument answer;
  ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
  EXPECT_EQ(answer["actions"].size(), 270u);
}

// A name another rule owns is echoed in part: whole, the reason for a 16 KB name was put together
// in a block of 32 KB and serialized into another.
TEST_F(LargeAnswers, ARefusalEchoesALongNameInPart) {
  const std::string name(16000, 'n');
  const std::string body =
      R"({"name":")" + name +
      R"(","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  ASSERT_GT(this->create(body.c_str()), 0u);
  AsyncWebServerRequest request(HTTP_POST, "/automation-editor/api/save", body);
  this->fetch(request);
  ASSERT_EQ(request.response_code, 400);
  std::printf("POST save, a 16000-byte name taken: %zu bytes; largest block %zu\n", request.response_body.size(),
              largest_block.load());
  JsonDocument answer;
  ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
  EXPECT_EQ(answer["error"].as<std::string>(),
            "An automation named \"" + std::string(64, 'n') + "\u2026\" already exists");
  // The body is 16 KB and its name a block of that size; nothing twice that.
  EXPECT_LT(largest_block.load(), 30721u);
}

}  // namespace esphome::web_automation_editor::testing
#endif
