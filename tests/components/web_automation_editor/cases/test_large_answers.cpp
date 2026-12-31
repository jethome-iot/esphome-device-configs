#include "common.h"
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <functional>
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
// What is alive at once of what the request took: a fixed table of its blocks, since the hooks
// cannot allocate. The device's heap is a few regions of 30-110 KB, so the sum counts as much as
// the largest.
constexpr size_t SLOTS = 1 << 16;
const volatile void *const TOMB = reinterpret_cast<const volatile void *>(1);
const volatile void *slot_ptr[SLOTS];
size_t slot_size[SLOTS];
size_t live{0};
size_t peak_live{0};
size_t slot_of(const volatile void *ptr) { return (reinterpret_cast<uintptr_t>(ptr) >> 4) & (SLOTS - 1); }
void on_malloc(const volatile void *ptr, size_t size) {
  if (!probing.load(std::memory_order_relaxed) || AsyncResponseStream::recording_for_test > 0)
    return;
  size_t seen = largest_block.load(std::memory_order_relaxed);
  while (size > seen && !largest_block.compare_exchange_weak(seen, size)) {
  }
  for (size_t i = slot_of(ptr);; i = (i + 1) & (SLOTS - 1)) {
    if (slot_ptr[i] == nullptr || slot_ptr[i] == TOMB) {
      slot_ptr[i] = ptr;
      slot_size[i] = size;
      break;
    }
  }
  live += size;
  peak_live = std::max(peak_live, live);
}
void on_free(const volatile void *ptr) {
  if (ptr == nullptr)
    return;
  for (size_t i = slot_of(ptr); slot_ptr[i] != nullptr; i = (i + 1) & (SLOTS - 1)) {
    if (slot_ptr[i] == ptr) {
      slot_ptr[i] = TOMB;
      live -= slot_size[i];
      return;
    }
  }
}

// A rule of about 600 bytes: a name and actions that are all different, so no two rules share
// their text.
std::string busy_rule(int n) {
  const std::string tag = std::to_string(n);
  std::string rule =
      R"({"id":)" + std::to_string(n + 1) + R"(,"name":"Rule )" + tag +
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
  // Counts what `run` takes: largest_block and peak_live. Not a template: the hooks are installed
  // once, and each installed pair would count every block again.
  void probe(const std::function<void()> &run) {
    static const bool hooked = __sanitizer_install_malloc_and_free_hooks(on_malloc, on_free) != 0;
    ASSERT_TRUE(hooked);
    largest_block.store(0);
    for (size_t i = 0; i < SLOTS; i++)
      slot_ptr[i] = nullptr;
    live = 0;
    peak_live = 0;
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

  // The file of rule `n`, for load_file().
  std::string write_rule(int n, const std::string &json) {
    const std::string path = this->rules() + "/rule_" + std::to_string(n) + ".json";
    std::ofstream(path) << json;
    return path;
  }

  // Loaded from files, as a boot does: a boot takes more rules than an add.
  std::vector<uint32_t> make_rules(int count) {
    std::vector<uint32_t> ids;
    for (int i = 0; i < count; i++) {
      this->engine->load_file(this->write_rule(i, busy_rule(i)));
      ids.push_back(i + 1);
    }
    EXPECT_EQ(this->engine->configs().size(), static_cast<size_t>(count));
    return ids;
  }

  // The answer arrived in chunks no larger than the editor's buffer, and the largest block taken
  // meanwhile is far below what one string of the answer would have needed.
  static void expect_chunked(const AsyncWebServerRequest &request, size_t past) {
    EXPECT_GT(request.response_body.size(), past);
    EXPECT_LE(request.response_largest_print, 512u);
    EXPECT_GE(request.response_prints, (request.response_body.size() + 511) / 512u);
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

// A rule deleted while the export walks the list is left out if it was still to come, and the walk
// keeps its place: the ids were taken first, so a rule deleted after it went out moves none of the
// others, where walking the list by index would skip the one after it.
TEST_F(LargeAnswers, ExportLeavesOutARuleDeletedOnTheWay) {
  const std::vector<uint32_t> ids = this->make_rules(40);
  const uint32_t ahead = ids[30];
  const uint32_t sent = ids[0];
  const int before = this->engine->jobs;
  // Job 1 takes the ids, job 2 the first rules, job 3 the next.
  int removed = 0;
  this->engine->before_job = [this, before, ahead, sent, &removed](int jobs) {
    if (jobs == before + 2 || jobs == before + 3) {
      EXPECT_TRUE(this->engine->remove_automation(jobs == before + 2 ? ahead : sent));
      removed++;
    }
  };
  Reply exported = this->get("export");
  this->engine->before_job = nullptr;
  ASSERT_EQ(exported.code, 200);
  // Both ran: with fewer jobs the second never fires, and a walk by index would pass as well.
  ASSERT_EQ(removed, 2);
  std::vector<uint32_t> want;
  for (uint32_t id : ids) {
    if (id != ahead)
      want.push_back(id);
  }
  std::vector<uint32_t> got;
  for (JsonObject rule : exported["automations"].as<JsonArray>())
    got.push_back(rule["id"].as<uint32_t>());
  EXPECT_EQ(got, want);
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
  auto list = [](const char *item, size_t count) {
    std::string out = "[";
    for (size_t i = 0; i < count; i++)
      out += std::string(i > 0 ? "," : "") + item;
    return out + "]";
  };
  // Both branches at the limit, and triggers to take the answer past 15 360 bytes.
  const char *const turn_on = R"({"source":"switch","type":"turn_on","object_id":"relay_1"})";
  const std::string rule = R"({"name":"Many steps","enabled":true,"mode":"single","triggers":)" +
                           list(R"({"source":"input","type":"press","object_id":"in_1"})", 12) +
                           R"(,"condition":{"type":"input","object_id":"in_1"},"actions":)" +
                           list(turn_on, automations::MAX_ACTIONS) + R"(,"else_actions":)" +
                           list(turn_on, automations::MAX_ACTIONS) + "}";
  ASSERT_LE(rule.size(), 16384u);
  const uint32_t id = this->create(rule.c_str());
  ASSERT_GT(id, 0u);
  AsyncWebServerRequest request(HTTP_GET, "/automation-editor/api/get?id=" + std::to_string(id));
  this->fetch(request);
  ASSERT_EQ(request.response_code, 200);
  std::printf("GET get, 256 actions: %zu bytes in %zu chunks; largest block %zu\n", request.response_body.size(),
              request.response_prints, largest_block.load());
  expect_chunked(request, 15360);
  JsonDocument answer;
  ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
  EXPECT_EQ(answer["actions"].size(), automations::MAX_ACTIONS);
  EXPECT_EQ(answer["else_actions"].size(), automations::MAX_ACTIONS);
}

// A name of 16 000 bytes is refused from the parsed body, before a config copies it and before
// the loop task sees it: through a save it was held a few times over, and the board aborted (#402's
// bench).
// So is one that breaks UTF-8 at its first byte, and a name that is not a string is no name: neither
// is copied whole into the config on the way.
TEST_F(LargeAnswers, ALongNameIsRefusedBeforeTheEngineSeesIt) {
  const std::string text(16000, 'n');
  struct Case {
    std::string name;
    const char *error;
  };
  for (const Case &c : {Case{"\"" + text + "\"", "Name is longer than 48 characters"},
                        Case{"\"\xff" + text + "\"", "Name is longer than 48 characters"},
                        Case{R"({"a":")" + text + R"("})", "Failed to parse automation config"},
                        Case{R"([")" + text + R"("])", "Failed to parse automation config"}}) {
    const std::string body =
        R"({"name":)" + c.name +
        R"(,"triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
    this->engine->jobs = 0;
    AsyncWebServerRequest request(HTTP_POST, "/automation-editor/api/save", body);
    this->fetch(request);
    ASSERT_EQ(request.response_code, 400) << c.name.substr(0, 8);
    std::printf("POST save, a 16000-byte name %.8s: %zu bytes; largest block %zu\n", c.name.c_str(),
                request.response_body.size(), largest_block.load());
    JsonDocument answer;
    ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
    EXPECT_EQ(answer["error"].as<std::string>(), c.error) << c.name.substr(0, 8);
    EXPECT_EQ(this->engine->jobs, 0) << c.name.substr(0, 8);
    // The body is 16 KB and its name a block of that size; nothing twice that.
    EXPECT_LT(largest_block.load(), 30721u) << c.name.substr(0, 8);
  }
}

// A save holds the rule a few times over at most: the body until it is parsed, the parsed config,
// its name key, its document as the file is written. Before, it held the config four times and
// each name key as four strings, with the body, the parse and a buffer of the file alongside: a
// rule of 270 actions kept 146 KB alive on the host. The figures are the host's, where the
// stand-in copies the body once more; the device's structures are smaller.
class SaveFootprint : public LargeAnswers {
 protected:
  size_t save(const std::string &body, int expect) {
    AsyncWebServerRequest request(HTTP_POST, "/automation-editor/api/save", body);
    this->fetch(request);
    EXPECT_EQ(request.response_code, expect) << request.response_body;
    return peak_live;
  }
};

// The bench's set: 28 rules named by 1 000 bytes, as files an older firmware took before the name
// limit, loaded as load_file() reads them, before the boot's cut to the limit (#440): rows that
// large. Built whole, the list's document held every row at once,
// which left a device too little heap to take in packets (#402's bench). Read a few rules at a
// time, neither answer holds much more than a batch.
TEST_F(SaveFootprint, ListAndExportHoldABatchAtATime) {
  mkdir(this->rules().c_str(), 0755);
  for (int n = 0; n < 28; n++) {
    const std::string head = "Bench rule " + std::to_string(100 + n) + " ";
    const std::string path = this->rules() + "/bench_" + std::to_string(n) + ".json";
    {
      std::ofstream file(path);
      file << R"({"id":)" << n + 1 << R"(,"name":")" << head << std::string(1000 - head.size(), 'x')
           << R"(","enabled":false,"triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})";
    }
    this->engine->load_file(path);
  }
  ASSERT_EQ(this->engine->configs().size(), 28u);
  for (const char *route : {"list", "export"}) {
    AsyncWebServerRequest request(HTTP_GET, std::string("/automation-editor/api/") + route);
    this->fetch(request);
    ASSERT_EQ(request.response_code, 200);
    std::printf("GET %s, 28 rules named by 1000 bytes: %zu bytes; peak alive %zu\n", route,
                request.response_body.size(), peak_live);
    EXPECT_GT(request.response_body.size(), 28000u);
    EXPECT_LT(peak_live, 16384u) << route;
  }
}

// Each rule's config sits in a block of its own. One array of the configs themselves doubled at the
// 129th rule, to a block of 256 configs while the one of 128 was still held, and the board aborted
// there (#403).
TEST_F(SaveFootprint, The129thRuleTakesNoBlockForAllOfThem) {
  auto rule = [](int n) {
    return R"({"id":)" + std::to_string(n + 1) + R"(,"name":"Rule )" + std::to_string(n) +
           R"(","enabled":false,"triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})";
  };
  for (int n = 0; n < 128; n++)
    this->engine->load_file(this->write_rule(n, rule(n)));
  ASSERT_EQ(this->engine->configs().size(), 128u);
  const std::string path = this->write_rule(128, rule(128));
  this->probe([&]() { this->engine->load_file(path); });
  ASSERT_EQ(this->engine->configs().size(), 129u);
  std::printf("The 129th rule's load: largest block %zu (an array of 128 configs is %zu)\n", largest_block.load(),
              128 * sizeof(automations::AutomationConfig));
  EXPECT_LT(largest_block.load(), 128 * sizeof(automations::AutomationConfig));
}

// The body is taken in one block of its size as its first chunk lands. Grown a chunk at a time, a
// string of 16 KB needed a block of 23 361 bytes in web_server_idf's full chunks of 1 460, while the one
// of 11 681 before it was still held, and the board aborted there on a heap that had no such block
// (#402's bench).
TEST_F(SaveFootprint, ABodyIsTakenInOneBlockOfItsSize) {
  std::string body = R"({"name":")" + std::string(15800, 'n') +
                     R"(","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})";
  AsyncWebServerRequest request(HTTP_POST, "/automation-editor/api/save", body);
  request.set_header("Host", HOST);
  this->probe([&]() {
    for (size_t index = 0; index < body.size(); index += 1460) {
      const size_t len = std::min<size_t>(1460, body.size() - index);
      this->editor->handleBody(&request, reinterpret_cast<uint8_t *>(&body[index]), len, index, body.size());
    }
  });
  std::printf("POST save, a %zu-byte body taken in chunks of 1460: largest block %zu, peak alive %zu\n", body.size(),
              largest_block.load(), peak_live);
  EXPECT_EQ(largest_block.load(), body.size());
  EXPECT_EQ(peak_live, body.size());
  // Past the name limit, so refused once taken in: the reason says every byte arrived in place,
  // where a chunk lost or put in the wrong place reads as an empty body or broken JSON.
  this->editor->handleRequest(&request);
  ASSERT_EQ(request.response_code, 400) << request.response_body;
  JsonDocument answer;
  ASSERT_EQ(deserializeJson(answer, request.response_body), DeserializationError::Ok);
  EXPECT_EQ(answer["error"].as<std::string>(), "Name is longer than 48 characters");
}

// A cron trigger is read where the parsed document holds its text: no copy of the text or of its
// fields, so a field as long as the body takes no block of its length.
TEST_F(SaveFootprint, ACronTriggerIsReadWhereTheDocumentHoldsIt) {
  std::string seconds = "0";
  while (seconds.size() < 15000)
    seconds += ",0";
  JsonDocument doc;
  ASSERT_EQ(deserializeJson(doc, R"({"name":"Cron","triggers":[{"source":"cron","cron":")" + seconds +
                                     R"( * * * * *"}],"actions":[{"source":"delay","delay_ms":1000}]})"),
            DeserializationError::Ok);
  automations::AutomationConfig config;
  bool parsed = false;
  this->probe([&]() { parsed = config.deserialize(doc.as<JsonObject>()); });
  ASSERT_TRUE(parsed);
  ASSERT_EQ(config.triggers.size(), 1u);
  EXPECT_EQ(config.triggers[0].cron_seconds.size(), 1u);
  std::printf("deserialize, a %zu-byte cron field: largest block %zu, peak alive %zu\n", seconds.size(),
              largest_block.load(), peak_live);
  EXPECT_LT(largest_block.load(), 1024u);
  EXPECT_LT(peak_live, 2048u);
}

// A string longer than its key takes is refused where the document holds it, before a copy: one as
// long as the body takes no block of its length (#466).
TEST_F(SaveFootprint, AStringPastItsLongestIsRefusedWithoutACopy) {
  const std::string text(15000, 'a');
  const std::string startup = R"({"name":"Long","triggers":[{"source":"startup"}],)";
  for (const std::string &rule : {
           R"({"name":"Long","triggers":[{"source":"input","type":"press","object_id":")" + text + R"("}]})",
           startup + R"("mode":")" + text + R"(","actions":[]})",
           startup + R"("actions":[{"source":"climate","type":"turn_on","climate":")" + text + R"("}]})",
           startup + R"("actions":[{"source":"climate","type":"set_preset","climate":"attic","preset":")" + text +
               R"("}]})",
       }) {
    JsonDocument doc;
    ASSERT_EQ(deserializeJson(doc, rule), DeserializationError::Ok);
    automations::AutomationConfig config;
    std::string error;
    bool parsed = true;
    this->probe([&]() { parsed = config.deserialize(doc.as<JsonObject>(), &error); });
    EXPECT_FALSE(parsed) << rule.substr(0, 80);
    EXPECT_NE(error, "") << rule.substr(0, 80);
    std::printf("deserialize, a %zu-byte string refused (%s): largest block %zu, peak alive %zu\n", text.size(),
                error.c_str(), largest_block.load(), peak_live);
    EXPECT_LT(largest_block.load(), 1024u) << rule.substr(0, 80);
  }
}

TEST_F(SaveFootprint, ManyActionsAreHeldAFewTimesAtMost) {
  // Both branches at the limit.
  std::string steps = "[";
  for (size_t i = 0; i < automations::MAX_ACTIONS; i++)
    steps += std::string(i > 0 ? "," : "") + R"({"source":"delay","delay_ms":1000})";
  steps += "]";
  const std::string body = R"({"name":"Many steps","triggers":[{"source":"startup"}],"actions":)" + steps +
                           R"(,"else_actions":)" + steps + "}";
  const size_t created = this->save(body, 200);
  // Written: the file is part of what the peak counts.
  EXPECT_EQ(this->files(), std::vector<std::string>{"many_steps.json"});
  const size_t taken = this->save(body, 400);
  std::printf("POST save, 256 actions (%zu B): peak alive %zu new, %zu taken\n", body.size(), created, taken);
  EXPECT_LT(created, 11 * body.size());
  EXPECT_LT(taken, 6 * body.size());
}

}  // namespace esphome::web_automation_editor::testing
#endif
