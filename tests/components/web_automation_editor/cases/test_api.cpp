#include "common.h"
#include <sys/stat.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include "esphome/components/automations/automation_config.h"

namespace esphome::web_automation_editor::testing {

TEST_F(Editor, ClaimsOnlyItsRoutes) {
  for (const char *target :
       {"/", "/automation-editor", "/automation-editor/", "/automation-editor/api/", "/automation-editor/api/list/",
        "/automation-editor/api/listing", "/files/list", "/automation-editor/api/nothing"}) {
    AsyncWebServerRequest request(HTTP_GET, target);
    EXPECT_FALSE(this->base.get_server()->dispatch(request)) << target;
  }
  Reply reply = this->get("ping");
  EXPECT_TRUE(reply.claimed);
  EXPECT_EQ(reply.code, 200);
  EXPECT_EQ(reply.body, R"({"status":"ok"})");
}

TEST_F(Editor, AnotherPrefixMovesTheRoutes) {
  TestEditor other(&this->base, this->engine);
  other.set_url_prefix("/rules");
  other.setup();
  AsyncWebServerRequest request(HTTP_GET, "/rules/api/ping");
  EXPECT_TRUE(this->base.get_server()->dispatch(request));
  EXPECT_EQ(request.response_code, 200);
}

TEST_F(Editor, MutatingRoutesArePostOnlyAndTheRestGetOnly) {
  for (const char *route : {"save", "delete?id=1", "run?id=1", "reboot"}) {
    Reply reply = this->get(route);
    EXPECT_TRUE(reply.claimed) << route;
    EXPECT_EQ(reply.code, 405) << route;
    EXPECT_EQ(reply.error(), "Method not allowed") << route;
  }
  for (const char *route : {"list", "get?id=1", "export", "entities", "schema", "ping"}) {
    Reply reply = this->post(route);
    EXPECT_EQ(reply.code, 405) << route;
  }
  EXPECT_EQ(this->editor->reboots, 0);
  EXPECT_TRUE(this->files().empty());
}

TEST_F(Editor, AnEmptyEngineListsNothing) {
  EXPECT_EQ(this->get("list").body, R"({"automations":[],"not_loaded":[]})");
  EXPECT_EQ(this->get("export").body, R"({"version":1,"automations":[],"not_loaded":[]})");
}

TEST_F(Editor, SaveCreatesARuleTheOtherRoutesThenSee) {
  Reply saved = this->post("save", FAN);
  ASSERT_EQ(saved.code, 200) << saved.body;
  EXPECT_TRUE(saved["success"].as<bool>());
  EXPECT_EQ(saved.message(), "Automation created");
  const uint32_t id = saved["id"];
  ASSERT_GT(id, 0u);

  Reply list = this->get("list");
  JsonArray rows = list["automations"];
  ASSERT_EQ(rows.size(), 1u);
  JsonObject row = rows[0];
  EXPECT_EQ(row["id"].as<uint32_t>(), id);
  EXPECT_EQ(row["name"].as<std::string>(), "Fan \"on\" when hot");
  EXPECT_FALSE(row["enabled"].as<bool>());
  EXPECT_EQ(row["trigger_count"].as<int>(), 1);
  EXPECT_EQ(row["action_count"].as<int>(), 2);
  EXPECT_EQ(row["else_action_count"].as<int>(), 1);
  EXPECT_EQ(row["mode"].as<std::string>(), "restart");
  EXPECT_TRUE(row["built"].as<bool>());
  EXPECT_EQ(row["build_error"].as<std::string>(), "");
  EXPECT_FALSE(row["running"].as<bool>());
  // There, and null: it has not run since boot.
  EXPECT_TRUE(row["last_run_s"].isNull());
  EXPECT_NE(list.body.find(R"("last_run_s":null)"), std::string::npos) << list.body;

  Reply got = this->get("get?id=" + std::to_string(id));
  ASSERT_EQ(got.code, 200) << got.body;
  EXPECT_EQ(got["id"].as<uint32_t>(), id);
  EXPECT_EQ(got["name"].as<std::string>(), "Fan \"on\" when hot");
  EXPECT_EQ(got["condition"]["object_id"].as<std::string>(), "in_1");
  EXPECT_EQ(got["actions"][1]["delay_ms"].as<int>(), 5000);

  EXPECT_EQ(this->files(), std::vector<std::string>{"fan_on_when_hot.json"});
}

// As the other stores answer it: a save whose file the folder refuses is a 500 and changes nothing,
// a create or an update alike.
TEST_F(Editor, ASaveTheFolderRefusesIs500AndChangesNothing) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  std::string other = PORCH_LIGHT;
  other.replace(other.find("Porch light"), 11, "Hall light");
  std::string renamed = other;
  renamed.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  chmod(this->rules().c_str(), 0500);
  for (const std::string &body : {other, renamed}) {
    Reply reply = this->post("save", body);
    EXPECT_EQ(reply.code, 500) << reply.body;
    EXPECT_EQ(reply.error(), "The automation's file could not be written");
  }
  chmod(this->rules().c_str(), 0755);
  Reply list = this->get("list");
  ASSERT_EQ(list["automations"].size(), 1u);
  EXPECT_EQ(list["automations"][0]["name"].as<std::string>(), "Porch light");
  EXPECT_EQ(this->files(), std::vector<std::string>{"porch_light.json"});
}

// A delete is done whatever the flash does; the answer says whether it lasts, as the thermostats'
// and the schedules' do.
TEST_F(Editor, ADeleteThatCannotReachItsFileSaysItComesBack) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  chmod(this->rules().c_str(), 0500);
  chmod((this->rules() + "/porch_light.json").c_str(), 0444);
  Reply reply = this->post("delete?id=" + std::to_string(id));
  chmod(this->rules().c_str(), 0755);
  chmod((this->rules() + "/porch_light.json").c_str(), 0644);
  EXPECT_EQ(reply.code, 200) << reply.body;
  EXPECT_EQ(reply.message(), "Automation deleted; its file could not be removed, so it comes back at the next boot");
  ASSERT_TRUE(reply.json["persisted"].is<bool>()) << reply.body;
  EXPECT_FALSE(reply.json["persisted"].as<bool>()) << reply.body;
  EXPECT_EQ(this->get("list").body, R"({"automations":[],"not_loaded":[]})");
}

// A rename whose old file can be neither removed nor blanked is saved, and says the rule comes back
// under its old name at the next boot, as a delete says it.
TEST_F(Editor, ARenameThatCannotDropTheOldFileSaysItComesBack) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  this->engine->undeletable.push_back("porch_light.json");
  chmod((this->rules() + "/porch_light.json").c_str(), 0444);
  std::string renamed = PORCH_LIGHT;
  renamed.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  renamed.replace(renamed.find("Porch light"), 11, "Hall light");
  Reply reply = this->post("save", renamed);
  chmod((this->rules() + "/porch_light.json").c_str(), 0644);
  this->engine->undeletable.clear();
  ASSERT_EQ(reply.code, 200) << reply.body;
  EXPECT_EQ(reply.message(),
            "Automation updated; its old file could not be removed, so it comes back under its old name at the next "
            "boot");
  ASSERT_TRUE(reply.json["persisted"].is<bool>()) << reply.body;
  EXPECT_FALSE(reply.json["persisted"].as<bool>());
}

TEST_F(Editor, SaveWithAnIdUpdatesThatRule) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  std::string renamed = PORCH_LIGHT;
  renamed.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  renamed.replace(renamed.find("Porch light"), 11, "Hall light");

  Reply reply = this->post("save", renamed);
  ASSERT_EQ(reply.code, 200) << reply.body;
  EXPECT_EQ(reply.message(), "Automation updated");
  EXPECT_FALSE(reply.json["id"].is<uint32_t>());
  EXPECT_TRUE(reply.json["persisted"].as<bool>()) << reply.body;

  Reply list = this->get("list");
  ASSERT_EQ(list["automations"].size(), 1u);
  EXPECT_EQ(list["automations"][0]["id"].as<uint32_t>(), id);
  EXPECT_EQ(list["automations"][0]["name"].as<std::string>(), "Hall light");
  EXPECT_EQ(this->files(), std::vector<std::string>{"hall_light.json"});
}

TEST_F(Editor, SaveRefusesANameAnotherRuleOwns) {
  ASSERT_GT(this->create(PORCH_LIGHT), 0u);
  std::string clash = PORCH_LIGHT;
  clash.replace(clash.find("Porch light"), 11, "porch-LIGHT");
  Reply reply = this->post("save", clash);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "An automation named \"porch-LIGHT\" already exists");
  EXPECT_EQ(this->get("list")["automations"].size(), 1u);

  // A name within the limit is quoted whole, however many bytes its letters take.
  std::string cyrillic;
  for (int i = 0; i < 48; i++)
    cyrillic += "ж";
  std::string first = PORCH_LIGHT;
  first.replace(first.find("Porch light"), 11, cyrillic);
  ASSERT_GT(this->create(first.c_str()), 0u);
  std::string second = PORCH_LIGHT;
  second.replace(second.find("Porch light"), 11, "Ж" + cyrillic.substr(2));
  reply = this->post("save", second);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "An automation named \"Ж" + cyrillic.substr(2) + "\" already exists");
}

// The two agree in their first 48 bytes, all a file name on the device holds.
TEST_F(Editor, SaveTakesTwoLongNamesThatStartAlike) {
  for (const char *name : {"Свет на кухне по вечерам в будни", "Свет на кухне по вечерам в выходные"}) {
    std::string json = PORCH_LIGHT;
    json.replace(json.find("Porch light"), 11, name);
    EXPECT_GT(this->create(json.c_str()), 0u) << name;
  }
  EXPECT_EQ(this->get("list")["automations"].size(), 2u);
  EXPECT_EQ(this->files().size(), 2u);
}

TEST_F(Editor, SaveRefusesAControlCharacterInTheName) {
  std::string json = PORCH_LIGHT;
  json.replace(json.find("Porch light"), 11, "Porch\\u0007light");
  Reply reply = this->post("save", json);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Name cannot contain control characters");
  EXPECT_TRUE(this->files().empty());
}

TEST_F(Editor, SaveRefusesWhatItCannotRead) {
  struct Case {
    const char *body;
    const char *content_type;
    const char *error;
  };
  for (const Case &c : {
           Case{"", "application/json", "Empty request body"},
           // A form is parsed into fields by the server and never reaches the body.
           Case{PORCH_LIGHT, "application/x-www-form-urlencoded", "Empty request body"},
           Case{R"({"name":"Broken","triggers":[)", "application/json", "JSON parse error: IncompleteInput"},
           Case{R"({"name":"Bad","triggers":[{"source":"inupt","type":"press","object_id":"in_1"}],"actions":[]})",
                "application/json", "Failed to parse automation config"},
       }) {
    Reply reply = this->call(HTTP_POST, "save", c.body, c.content_type);
    EXPECT_EQ(reply.code, 400) << c.body;
    EXPECT_EQ(reply.error(), c.error) << c.body;
  }
  EXPECT_TRUE(this->files().empty());
}

// Condition groups nest as deep as a rule's file reads them back, 4: a body one group deeper is
// refused as it is parsed (#472).
TEST_F(Editor, SaveTakesGroupsFourDeepAndRefusesAFifth) {
  auto nested = [](size_t depth) {
    std::string condition = R"({"type":"input","object_id":"in_1"})";
    for (size_t i = 0; i < depth; i++)
      condition = R"({"type":"or","conditions":[)" + condition + "]}";
    return R"({"name":"Deep","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":)" +
           condition + R"(,"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  };
  Reply deep = this->post("save", nested(5));
  EXPECT_EQ(deep.code, 400);
  EXPECT_EQ(deep.error(), "JSON parse error: TooDeep");
  EXPECT_TRUE(this->files().empty());
  EXPECT_GT(this->create(nested(4).c_str()), 0u);
}

TEST_F(Editor, SaveRefusesABodyOverTheFileLimit) {
  std::string padded = PORCH_LIGHT;
  padded.replace(1, 0, "\"note\":\"" + std::string(16384, 'x') + "\",");
  Reply reply = this->post("save", padded);
  EXPECT_EQ(reply.code, 413);
  EXPECT_EQ(reply.error(), "Request body over 16 KiB");
  EXPECT_TRUE(this->files().empty());
  // The refusal leaves nothing behind for the next request.
  EXPECT_GT(this->create(PORCH_LIGHT), 0u);
}

// A heap that hands out `left` bytes in all, then refuses.
struct BudgetAllocator : ArduinoJson::Allocator {
  explicit BudgetAllocator(size_t budget) : left(budget) {}
  void *allocate(size_t size) override {
    if (size > this->left)
      return nullptr;
    this->left -= size;
    return malloc(size);
  }
  void deallocate(void *ptr) override { free(ptr); }
  void *reallocate(void *ptr, size_t size) override {
    if (size > this->left)
      return nullptr;
    this->left -= size;
    return realloc(ptr, size);
  }
  size_t left;
};

// The body is taken whole or not at all: on a heap that cannot hold it, the save is refused as a
// moment's shortage, and nothing changes.
TEST_F(Editor, ABodyTheHeapCannotHoldIsRefused) {
  BudgetAllocator none(0);
  this->editor->allocator = &none;
  Reply reply = this->post("save", PORCH_LIGHT);
  this->editor->allocator = nullptr;
  EXPECT_EQ(reply.code, 503);
  EXPECT_EQ(reply.error(), "Device is low on memory; try again");
  EXPECT_TRUE(this->files().empty());
  EXPECT_EQ(this->get("list").body, R"({"automations":[],"not_loaded":[]})");
  // The refusal leaves nothing behind for the next request.
  EXPECT_GT(this->create(PORCH_LIGHT), 0u);
}

TEST_F(Editor, ABodyTheParserRunsOutOfHeapOnIsRefused) {
  const std::string body = PORCH_LIGHT;
  BudgetAllocator tight(body.size() + 64);
  this->editor->allocator = &tight;
  Reply reply = this->post("save", body);
  this->editor->allocator = nullptr;
  EXPECT_EQ(reply.code, 503);
  EXPECT_EQ(reply.error(), "Device is low on memory; try again");
  EXPECT_TRUE(this->files().empty());
}

// A name is at most 48 characters, counted as characters: 48 Cyrillic letters pass. A longer one
// is refused from the parsed body, before the engine sees it.
TEST_F(Editor, ANameIsAtMost48Characters) {
  std::string cyrillic;
  for (int i = 0; i < 48; i++)
    cyrillic += "ж";
  std::string fits = PORCH_LIGHT;
  fits.replace(fits.find("Porch light"), 11, cyrillic);
  EXPECT_EQ(this->post("save", fits).code, 200);

  for (const std::string &name : {cyrillic + "ы", std::string(49, 'n')}) {
    std::string body = PORCH_LIGHT;
    body.replace(body.find("Porch light"), 11, name);
    this->engine->jobs = 0;
    Reply reply = this->post("save", body);
    EXPECT_EQ(reply.code, 400) << name;
    EXPECT_EQ(reply.error(), "Name is longer than 48 characters") << name;
    EXPECT_EQ(this->engine->jobs, 0) << name;
  }
  EXPECT_EQ(this->files().size(), 1u);
}

// A rule an older firmware saved with a longer name is cut to the limit at boot (#440); an export
// taken before still carries the long name, and an import of it is refused until it is shortened.
TEST_F(Editor, AnImportOfANameFromBeforeTheLimitIsRefused) {
  std::string old = PORCH_LIGHT;
  old.replace(old.find("Porch light"), 11, std::string(60, 'p'));
  Reply saved = this->post("save", old);
  EXPECT_EQ(saved.code, 400);
  EXPECT_EQ(saved.error(), "Name is longer than 48 characters");
  EXPECT_TRUE(this->files().empty());
  EXPECT_EQ(this->post("save", PORCH_LIGHT).code, 200);
}

// A save the heap cannot take leaves the room the rest of the device needs: refused before the
// names are compared, which copies the name twice, and nothing written.
TEST_F(Editor, ASaveTheHeapCannotTakeIsRefused) {
  this->engine->heap = []() { return automations::HeapRoom{automations::SAVE_HEAP_KEEP_BYTES, SIZE_MAX}; };
  Reply reply = this->post("save", PORCH_LIGHT);
  EXPECT_EQ(reply.code, 507);
  EXPECT_EQ(reply.error(), automations::NO_MEMORY_TO_SAVE);
  EXPECT_TRUE(this->files().empty());
  EXPECT_EQ(this->get("list").body, R"({"automations":[],"not_loaded":[]})");
  this->engine->heap = nullptr;
  EXPECT_GT(this->create(PORCH_LIGHT), 0u);
  // Before the names are compared: a name another rule owns is not what a short heap answers.
  this->engine->heap = []() { return automations::HeapRoom{automations::SAVE_HEAP_KEEP_BYTES, SIZE_MAX}; };
  reply = this->post("save", PORCH_LIGHT);
  EXPECT_EQ(reply.code, 507) << reply.body;
  EXPECT_EQ(reply.error(), automations::NO_MEMORY_TO_SAVE);
}

// Rule `number` as a body for save, with `id` when it updates one.
static std::string numbered(size_t number, uint32_t id = 0) {
  return "{" + (id > 0 ? "\"id\":" + std::to_string(id) + "," : std::string()) + R"("name":"Rule )" +
         std::to_string(number) + R"(","triggers":[{"source":"startup"}]})";
}

// The editor with as many rules as an add takes, numbered from 1 as their ids.
class FullEditor : public Editor {
 protected:
  void SetUp() override {
    Editor::SetUp();
    for (size_t i = 1; i <= automations::MAX_RULES_TO_ADD; i++)
      ASSERT_EQ(this->create(numbered(i).c_str()), i);
  }

  static constexpr const char *LIMIT = "This device allows 32 automations; delete one to add another";
};

// An add past the rule limit is 507 with the limit, as for schedules and thermostats; the rules
// there are still saved.
TEST_F(FullEditor, AnAddIs507WithTheLimit) {
  Reply refused = this->post("save", numbered(33));
  EXPECT_EQ(refused.code, 507) << refused.body;
  EXPECT_EQ(refused.error(), LIMIT);
  EXPECT_EQ(this->files().size(), automations::MAX_RULES_TO_ADD);
  Reply updated = this->post("save", numbered(1, 1));
  EXPECT_EQ(updated.code, 200) << updated.body;
}

// The limit answers before the files that wait on flash, as in the engine; once a delete frees a
// place, they answer.
TEST_F(FullEditor, TheLimitAnswersBeforeTheFilesThatWait) {
  std::ofstream(this->rules() + "/waits.json") << PORCH_LIGHT;
  this->engine->leave_on_flash("waits.json");
  Reply refused = this->post("save", numbered(33));
  EXPECT_EQ(refused.code, 507) << refused.body;
  EXPECT_EQ(refused.error(), LIMIT);
  ASSERT_EQ(this->post("delete?id=1").code, 200);
  refused = this->post("save", numbered(33));
  EXPECT_EQ(refused.code, 507) << refused.body;
  EXPECT_EQ(refused.error(), this->engine->files_wait_reason());
}

// Nor does a heap without the room to store the rule answer for the limit: more would not let the
// rule in, so no memory warning is logged either. The memory to read the rule is weighed before.
TEST_F(FullEditor, TheLimitAnswersBeforeAShortHeap) {
  this->engine->heap = []() { return automations::HeapRoom{automations::SAVE_HEAP_KEEP_BYTES, SIZE_MAX}; };
  warnings().clear();
  Reply refused = this->post("save", numbered(33));
  EXPECT_EQ(refused.code, 507) << refused.body;
  EXPECT_EQ(refused.error(), LIMIT);
  EXPECT_TRUE(warnings().empty()) << warnings().front();
  ASSERT_EQ(this->post("delete?id=1").code, 200);
  refused = this->post("save", numbered(33));
  EXPECT_EQ(refused.code, 507) << refused.body;
  EXPECT_EQ(refused.error(), automations::NO_MEMORY_TO_SAVE);
  EXPECT_EQ(warnings().size(), 1u);
}

// A name another rule owns is the second thing wrong with an add at the limit.
TEST_F(FullEditor, TheLimitAnswersBeforeATakenName) {
  Reply refused = this->post("save", numbered(7));
  EXPECT_EQ(refused.code, 507) << refused.body;
  EXPECT_EQ(refused.error(), LIMIT);
}

// An update that holds no more than the rule it replaces takes no room: a device at its floor can
// still switch a rule off or rename it short, as for a schedule. One that grows is refused.
TEST_F(Editor, AnUpdateThatDoesNotGrowNeedsNoRoom) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  this->engine->heap = []() { return automations::HeapRoom{automations::SAVE_HEAP_KEEP_BYTES, SIZE_MAX}; };
  std::string off = PORCH_LIGHT;
  off.replace(off.find("\"enabled\":true"), 14, "\"enabled\":false");
  off.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  Reply reply = this->post("save", off);
  EXPECT_EQ(reply.code, 200) << reply.body;
  const Reply before = this->get("get?id=" + std::to_string(id));
  ASSERT_EQ(before.code, 200);
  std::string grown = off;
  grown.replace(grown.find("\"actions\":["), 11,
                R"("actions":[{"source":"delay","delay_ms":1000},{"source":"delay","delay_ms":2000},)");
  reply = this->post("save", grown);
  EXPECT_EQ(reply.code, 507) << reply.body;
  EXPECT_EQ(reply.error(), automations::NO_MEMORY_TO_SAVE);
  this->engine->heap = nullptr;
  EXPECT_EQ(this->get("get?id=" + std::to_string(id)).body, before.body);
}

// A rule with these many triggers, actions, else actions and members of an `and`.
static std::string many(size_t triggers, size_t actions, size_t else_actions, size_t members) {
  auto list = [](const char *item, size_t count) {
    std::string out = "[";
    for (size_t i = 0; i < count; i++)
      out += std::string(i > 0 ? "," : "") + item;
    return out + "]";
  };
  return R"({"name":"Many","triggers":)" + list(R"({"source":"startup"})", triggers) +
         R"(,"condition":{"type":"and","conditions":)" + list(R"({"type":"input","object_id":"in_1"})", members) +
         R"(},"actions":)" + list(R"({"source":"delay","delay_ms":1000})", actions) + R"(,"else_actions":)" +
         list(R"({"source":"delay","delay_ms":1000})", else_actions) + "}";
}

// A rule past the engine's limits is refused with the limit it passes, and nothing is written; one
// at every limit is saved.
TEST_F(Editor, ARulePastTheLimitsIs400WithTheLimit) {
  using automations::MAX_ACTIONS;
  using automations::MAX_CONDITIONS;
  using automations::MAX_TRIGGERS;
  struct Case {
    std::string body;
    const char *error;
  };
  const std::vector<Case> cases = {
      {many(MAX_TRIGGERS + 1, 1, 1, 1), "More than 64 triggers"},
      {many(1, MAX_ACTIONS + 1, 1, 1), "More than 128 actions"},
      {many(1, 1, MAX_ACTIONS + 1, 1), "More than 128 else actions"},
      {many(1, 1, 1, MAX_CONDITIONS), "More than 64 conditions"},
  };
  for (const Case &c : cases) {
    Reply refused = this->post("save", c.body);
    EXPECT_EQ(refused.code, 400) << c.error;
    EXPECT_EQ(refused.error(), c.error);
  }
  EXPECT_TRUE(this->files().empty());
  Reply saved = this->post("save", many(MAX_TRIGGERS, MAX_ACTIONS, MAX_ACTIONS, MAX_CONDITIONS - 1));
  EXPECT_EQ(saved.code, 200) << saved.body;
  EXPECT_EQ(this->files(), std::vector<std::string>{"many.json"});
}

// A body within the limits builds its lists only where one block holds them all: asked on the
// counts before the config is built, so a heap without one answers 507 rather than abort. A body
// past the limits is refused with the limit whatever the heap.
TEST_F(Editor, ASaveNeedsABlockForTheListsItsConfigBuilds) {
  // Its last trigger refuses it once it is built, so the answer says which check came first.
  std::string body = many(automations::MAX_TRIGGERS, 1, 1, 1);
  const size_t last = body.rfind(R"({"source":"startup"})");
  body.replace(last, 20, R"({"source":"inupt"})");
  // 64 triggers, an action in each branch, an `and` of one member.
  const size_t block = automations::MAX_TRIGGERS * sizeof(automations::TriggerConfig) +
                       2 * sizeof(automations::ActionConfig) + sizeof(automations::ConditionConfig);

  this->engine->heap = [block]() { return automations::HeapRoom{SIZE_MAX, block - 1}; };
  Reply reply = this->post("save", body);
  EXPECT_EQ(reply.code, 507) << reply.body;
  EXPECT_EQ(reply.error(), automations::NO_MEMORY_TO_SAVE);

  this->engine->heap = [block]() { return automations::HeapRoom{SIZE_MAX, block}; };
  reply = this->post("save", body);
  EXPECT_EQ(reply.code, 400) << reply.body;
  EXPECT_EQ(reply.error(), "Failed to parse automation config");

  this->engine->heap = []() { return automations::HeapRoom{SIZE_MAX, 0}; };
  reply = this->post("save", many(automations::MAX_TRIGGERS + 1, 1, 1, 1));
  EXPECT_EQ(reply.code, 400) << reply.body;
  EXPECT_EQ(reply.error(), "More than 64 triggers");
  this->engine->heap = nullptr;
  EXPECT_TRUE(this->files().empty());
}

// The cron triggers' fields and the climate configs are small allocations of their own: they need
// free memory, not room in the lists' block.
TEST_F(Editor, ASaveNeedsFreeMemoryForWhatItsListsHold) {
  // Its last trigger refuses it once it is built, so the answer says which check came first.
  const std::string every_second = R"({"source":"cron","cron":"* * * * * *"})";
  const std::string body =
      R"({"name":"Cron","triggers":[)" + every_second + "," + every_second +
      R"(,{"source":"inupt"}],"actions":[{"source":"climate","type":"turn_on","climate":"living-room"}]})";
  const size_t lists = 3 * sizeof(automations::TriggerConfig) + sizeof(automations::ActionConfig);
  const size_t all = lists + 2 * automations::CRON_VALUES_MAX + automations::CLIMATE_ACTION_BYTES;

  struct Case {
    automations::HeapRoom heap;
    int code;
  };
  const std::vector<Case> cases = {
      {{all, lists - 1}, 507},     // no block for the lists
      {{all - 1, SIZE_MAX}, 507},  // too little free for all of it
      {{all, lists}, 400},         // the block for the lists alone, and the room for the rest
  };
  for (const Case &c : cases) {
    this->engine->heap = [heap = c.heap]() { return heap; };
    Reply reply = this->post("save", body);
    EXPECT_EQ(reply.code, c.code) << c.heap.free << " " << c.heap.largest_block << " " << reply.body;
    EXPECT_EQ(reply.error(), c.code == 507 ? automations::NO_MEMORY_TO_SAVE : "Failed to parse automation config");
  }
  this->engine->heap = nullptr;
  EXPECT_TRUE(this->files().empty());
}

// A string longer than its key takes, or a value there that is not a string, is 400 with the reason,
// and nothing is written (#466).
TEST_F(Editor, AStringPastItsLongestIs400WithTheReason) {
  struct Case {
    std::string body;
    const char *error;
  };
  const std::string startup = R"({"name":"Long","triggers":[{"source":"startup"}],)";
  const std::vector<Case> cases = {
      {startup + R"("actions":[{"source":"switch","type":"toggle","object_id":")" + std::string(128, 'a') + R"("}]})",
       "\"object_id\" is longer than 127 bytes"},
      {startup + R"("actions":[{"source":"climate","type":"turn_on","climate":")" + std::string(49, 'a') + R"("}]})",
       "\"climate\" is longer than 48 bytes"},
      {startup + R"("mode":"parallels","actions":[]})", "\"mode\" is longer than 8 bytes"},
      {startup + R"("mode":5,"actions":[]})", "\"mode\" is not a string"},
  };
  for (const Case &c : cases) {
    Reply refused = this->post("save", c.body);
    EXPECT_EQ(refused.code, 400) << c.error;
    EXPECT_EQ(refused.error(), c.error);
  }
  EXPECT_TRUE(this->files().empty());
}

// The files the boot left because their rule is past the limits are listed with those it left for
// lack of memory, in name order, and hold no add back.
TEST_F(Editor, TheFilesPastTheLimitsAreListedAndHoldNoAddBack) {
  ASSERT_GT(this->create(PORCH_LIGHT), 0u);
  for (const char *name : {"a_past.json", "c_past.json"}) {
    std::ofstream file(this->rules() + "/" + name);
    file << PORCH_LIGHT;
    this->engine->leave_past_the_limits(name);
  }
  for (const char *route : {"list", "export"}) {
    Reply reply = this->get(route);
    ASSERT_EQ(reply.code, 200) << route;
    ASSERT_EQ(reply.json["not_loaded"].size(), 2u) << reply.body;
    EXPECT_EQ(reply.json["not_loaded"][0].as<std::string>(), "a_past.json");
    EXPECT_EQ(reply.json["not_loaded"][1].as<std::string>(), "c_past.json");
  }
  Reply saved = this->post("save", FAN);
  EXPECT_EQ(saved.code, 200) << saved.body;

  {
    std::ofstream file(this->rules() + "/b_waits.json");
    file << PORCH_LIGHT;
  }
  this->engine->leave_on_flash("b_waits.json");
  Reply listed = this->get("list");
  ASSERT_EQ(listed.json["not_loaded"].size(), 3u) << listed.body;
  EXPECT_EQ(listed.json["not_loaded"][1].as<std::string>(), "b_waits.json");
  saved = this->post("save", FAN);
  EXPECT_EQ(saved.code, 507);
  EXPECT_EQ(saved.error(),
            "1 saved rule was not loaded for lack of memory; delete it, or make room and restart, before adding or "
            "renaming a rule");
}

// The files the boot left on flash are named in the list and the export, so a client shows them
// without the log; while any waits an add or a rename is refused, as the engine refuses it, and
// nothing is written. The file API drops them without the editor: the names follow the folder.
TEST_F(Editor, TheFilesLeftOnFlashAreListedAndHoldAddsBack) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  // Names a person wrote over the file API, escaped as any other string.
  const std::vector<std::string> waiting{"hall \"x\\y\".json", "свет.json"};
  for (const std::string &name : waiting) {
    std::ofstream file(this->rules() + "/" + name);
    file << PORCH_LIGHT;
    this->engine->leave_on_flash(name);
  }
  for (const char *route : {"list", "export"}) {
    Reply reply = this->get(route);
    ASSERT_EQ(reply.code, 200) << route;
    EXPECT_EQ(reply.json["automations"].size(), 1u) << route;
    ASSERT_EQ(reply.json["not_loaded"].size(), 2u) << reply.body;
    EXPECT_EQ(reply.json["not_loaded"][0].as<std::string>(), waiting[0]);
    EXPECT_EQ(reply.json["not_loaded"][1].as<std::string>(), waiting[1]);
  }
  const std::vector<std::string> files = this->files();

  Reply saved = this->post("save", FAN);
  EXPECT_EQ(saved.code, 507);
  EXPECT_EQ(saved.error(),
            "2 saved rules were not loaded for lack of memory; delete them, or make room and restart, before "
            "adding or renaming a rule");
  // A rename moves the rule to another file, which the next boot could leave on flash in its stead.
  std::string renamed = PORCH_LIGHT;
  renamed.replace(renamed.find("Porch light"), 11, "Zone light");
  renamed.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  saved = this->post("save", renamed);
  EXPECT_EQ(saved.code, 507);
  EXPECT_EQ(saved.error(), this->engine->files_wait_reason());
  EXPECT_EQ(this->files(), files);
  // One that keeps its file goes through.
  std::string off = PORCH_LIGHT;
  off.replace(off.find("\"enabled\":true"), 14, "\"enabled\":false");
  off.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  EXPECT_EQ(this->post("save", off).code, 200);

  ASSERT_EQ(remove((this->rules() + "/" + waiting[0]).c_str()), 0);
  EXPECT_EQ(this->get("list").json["not_loaded"].size(), 1u);
  saved = this->post("save", FAN);
  EXPECT_EQ(saved.code, 507);
  EXPECT_EQ(saved.error(),
            "1 saved rule was not loaded for lack of memory; delete it, or make room and restart, before "
            "adding or renaming a rule");
  ASSERT_EQ(remove((this->rules() + "/" + waiting[1]).c_str()), 0);
  EXPECT_EQ(this->post("save", FAN).code, 200);
  EXPECT_EQ(this->post("save", renamed).code, 200);
}

// web_server_idf never reaches handleRequest when the receive fails midway, so the buffer
// outlives that request; the next one must not read it as its own.
TEST_F(Editor, ABodyLeftByAFailedReceiveIsNotTheNextRequests) {
  std::string partial = PORCH_LIGHT;
  AsyncWebServerRequest aborted(HTTP_POST, "/automation-editor/api/save", partial);
  this->editor->handleBody(&aborted, reinterpret_cast<uint8_t *>(&partial[0]), 20, 0, partial.size());

  Reply reply = this->post("save");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Empty request body");

  // A form of the same length never reaches handleBody; the leftover must not pass for it.
  this->editor->handleBody(&aborted, reinterpret_cast<uint8_t *>(&partial[0]), 20, 0, partial.size());
  reply = this->call(HTTP_POST, "save", std::string(partial.size(), 'x'), "application/x-www-form-urlencoded");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Empty request body");
  EXPECT_TRUE(this->files().empty());
}

TEST_F(Editor, DeleteRemovesTheRuleAndItsFile) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  Reply reply = this->post("delete?id=" + std::to_string(id));
  EXPECT_EQ(reply.code, 200) << reply.body;
  EXPECT_EQ(reply.message(), "Automation deleted");
  EXPECT_TRUE(reply.json["persisted"].as<bool>()) << reply.body;
  EXPECT_TRUE(this->files().empty());
  EXPECT_EQ(this->get("list").body, R"({"automations":[],"not_loaded":[]})");

  reply = this->post("delete?id=" + std::to_string(id));
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
  reply = this->post("delete");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Missing id parameter");
  reply = this->post("delete?id=1junk");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Invalid id parameter");
}

TEST_F(Editor, SaveWithAnUnknownIdIsNotFound) {
  Reply reply = this->post("save", R"({"id":77,"name":"Ghost","triggers":[],"actions":[]})");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
  EXPECT_TRUE(this->files().empty());
}

TEST_F(Editor, GetNeedsAnExistingId) {
  Reply reply = this->get("get");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Missing id parameter");
  for (const char *bad : {"get?id=", "get?id=0", "get?id=1junk", "get?id=-1", "get?id=0x1", "get?id=4294967296"}) {
    reply = this->get(bad);
    EXPECT_EQ(reply.code, 400) << bad;
    EXPECT_EQ(reply.error(), "Invalid id parameter") << bad;
  }
  reply = this->get("get?id=99");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
}

TEST_F(Editor, ExportHoldsEveryRuleAsGetReturnsIt) {
  const uint32_t porch = this->create(PORCH_LIGHT);
  const uint32_t fan = this->create(FAN);
  ASSERT_GT(porch, 0u);
  ASSERT_GT(fan, 0u);

  Reply exported = this->get("export");
  ASSERT_EQ(exported.code, 200);
  EXPECT_EQ(exported["version"].as<int>(), 1);
  JsonArray rules = exported["automations"];
  ASSERT_EQ(rules.size(), 2u);
  for (JsonObject rule : rules) {
    std::string one;
    serializeJson(rule, one);
    EXPECT_EQ(one, this->get("get?id=" + rule["id"].as<std::string>()).body);
  }
}

TEST_F(Editor, EntitiesListsWhatIsNotInternal) {
  Reply reply = this->get("entities");
  ASSERT_EQ(reply.code, 200);
  EXPECT_EQ(reply.body, R"({"binary_sensors":[{"object_id":"in_1","name":"In 1"}],)"
                        R"("sensors":[{"object_id":"temp","name":"Temp","unit":"°C"}],)"
                        R"("switches":[{"object_id":"relay_1","name":"Relay 1"}],"climates":[]})");
}

// A config switch is the device's own setting, not an output: the editor does not offer it, and a
// rule naming it is refused as one on a switch the device does not have.
TEST_F(Editor, AConfigSwitchIsNeitherListedNorTaken) {
  Reply reply = this->get("entities");
  ASSERT_EQ(reply.code, 200);
  std::vector<std::string> switches;
  for (JsonObject row : reply["switches"].as<JsonArray>())
    switches.push_back(row["object_id"].as<std::string>());
  EXPECT_EQ(switches, std::vector<std::string>{"relay_1"});

  reply = this->post(
      "save",
      R"({"name":"Unlock","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"turn_on","object_id":"config_switch"}]})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Action 1: switch not found");
  reply = this->post(
      "save",
      R"({"name":"Peek","triggers":[{"source":"startup"}],"condition":{"type":"switch","object_id":"config_switch"},"actions":[]})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Condition: switch not found");
  // An internal switch is neither listed nor readable either.
  reply = this->post(
      "save",
      R"({"name":"Hidden","triggers":[{"source":"startup"}],"condition":{"type":"switch","object_id":"hidden"},"actions":[]})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Condition: switch not found");
  EXPECT_TRUE(this->files().empty());
}

// The state comes back as the device writes it: a string, "true" when the request left it out.
TEST_F(Editor, SaveRoundTripsASwitchCondition) {
  static const char *const GATE =
      R"({"name":"Gate","enabled":true,"mode":"single","triggers":[{"source":"input","type":"press","object_id":"in_1"}],)"
      R"("condition":{"type":"switch","object_id":"relay_1","state":"false"},)"
      R"("actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  const uint32_t id = this->create(GATE);
  ASSERT_GT(id, 0u);
  std::string expected = GATE;
  expected.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  EXPECT_EQ(this->get("get?id=" + std::to_string(id)).body, expected);

  std::string bare = expected;
  bare.replace(bare.find(R"(,"state":"false")"), 16, "");
  Reply reply = this->post("save", bare);
  ASSERT_EQ(reply.code, 200) << reply.body;
  EXPECT_EQ(this->get("get?id=" + std::to_string(id))["condition"]["state"].as<std::string>(), "true");
}

// By the hub's id, which a rule names, running or not; the presets by the key a rule names.
TEST_F(Editor, EntitiesListsTheThermostatsAndTheirPresets) {
  ASSERT_EQ(add_thermostat("Living room"), "living-room");
  ASSERT_EQ(add_thermostat("Attic"), "attic");
  Reply reply = this->get("entities");
  ASSERT_EQ(reply.code, 200);
  EXPECT_NE(reply.body.find(R"("climates":[{"id":"attic","name":"Attic","presets":[{"key":"eco","name":"Eco"}]},)"
                            R"({"id":"living-room","name":"Living room","presets":[{"key":"eco","name":"Eco"}]}])"),
            std::string::npos)
      << reply.body;
}

static const char *const ECO_AT_STARTUP =
    R"({"name":"Eco","triggers":[{"source":"startup"}],)"
    R"("actions":[{"source":"climate","type":"set_preset","climate":"living-room","preset":"eco"}]})";

TEST_F(Editor, SaveTakesARuleOnAThermostatAndGetAnswersIt) {
  add_thermostat("Living room");
  const uint32_t id = this->create(ECO_AT_STARTUP);
  ASSERT_GT(id, 0u);
  Reply got = this->get("get?id=" + std::to_string(id));
  EXPECT_EQ(got["actions"][0]["climate"].as<std::string>(), "living-room");
  EXPECT_EQ(got["actions"][0]["preset"].as<std::string>(), "eco");
}

// Fail closed: what the rule names must be there, and the refusal says what is not.
TEST_F(Editor, SaveRefusesARuleOnAThermostatOrPresetThatIsNotThere) {
  Reply reply = this->post("save", ECO_AT_STARTUP);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), R"(Action 1: thermostat "living-room" not found)");

  add_thermostat("Living room");
  std::string boost = ECO_AT_STARTUP;
  boost.replace(boost.find(R"("preset":"eco")"), 14, R"("preset":"boost")");
  reply = this->post("save", boost);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), R"(Action 1: thermostat "living-room" has no preset "boost")");
  EXPECT_TRUE(this->files().empty());

  const uint32_t id = this->create(ECO_AT_STARTUP);
  ASSERT_GT(id, 0u);
  boost.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  reply = this->post("save", boost);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), R"(Action 1: thermostat "living-room" has no preset "boost")");
  EXPECT_EQ(this->get("get?id=" + std::to_string(id))["actions"][0]["preset"].as<std::string>(), "eco");

  // Any other missing entity says so too.
  reply = this->post(
      "save", R"({"name":"Lost","triggers":[{"source":"input","type":"press","object_id":"gone"}],"actions":[]})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Trigger 1: input not found");
}

// The list says which rules do not run and why: here the thermostat they name went away.
TEST_F(Editor, ListSaysWhichRulesAreNotBuiltAndWhy) {
  add_thermostat("Living room");
  ASSERT_GT(this->create(ECO_AT_STARTUP), 0u);
  ASSERT_GT(this->create(PORCH_LIGHT), 0u);
  ASSERT_TRUE(hub().remove("living-room").ok);

  Reply list = this->get("list");
  JsonArray rows = list["automations"];
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_FALSE(rows[0]["built"].as<bool>());
  EXPECT_EQ(rows[0]["build_error"].as<std::string>(), R"(Action 1: thermostat "living-room" not found)");
  EXPECT_TRUE(rows[1]["built"].as<bool>());
  EXPECT_EQ(rows[1]["build_error"].as<std::string>(), "");
  EXPECT_EQ(this->files().size(), 2u) << "the rule's file is kept";

  add_thermostat("Living room");
  EXPECT_TRUE(this->get("list")["automations"][0]["built"].as<bool>());
}

// The schema is a static string; this keeps every word in it one the engine's parsers take.
TEST_F(Editor, SchemaOffersOnlyWhatTheEngineParses) {
  Reply reply = this->get("schema");
  ASSERT_EQ(reply.code, 200);

  auto parses = [](const std::string &json, auto &config) {
    JsonDocument doc;
    if (deserializeJson(doc, json) != DeserializationError::Ok)
      return false;
    JsonObject obj = doc.as<JsonObject>();
    return config.deserialize(obj);
  };
  auto trigger = [&](const std::string &json) {
    automations::TriggerConfig config;
    return parses(json, config);
  };
  auto action = [&](const std::string &json) {
    automations::ActionConfig config;
    return parses(json, config);
  };
  auto condition = [&](const std::string &json) {
    automations::ConditionConfig config;
    return parses(json, config);
  };

  static const char *const THRESHOLDS = R"(,"threshold":1,"min_threshold":1,"max_threshold":2)";
  int words = 0;
  for (JsonObject entry : reply["triggers"].as<JsonArray>()) {
    const std::string type = entry["type"];
    const std::string object = type == "temperature" ? "temp" : type == "switch" ? "relay_1" : "in_1";
    if (entry["subtypes"].size() == 0) {
      const std::string cron = type == "cron" ? R"(,"cron":"0 * * * * *")" : "";
      EXPECT_TRUE(trigger(R"({"source":")" + type + "\"" + cron + "}")) << type;
      words++;
    }
    for (std::string subtype : entry["subtypes"].as<JsonArray>()) {
      EXPECT_TRUE(trigger(R"({"source":")" + type + R"(","type":")" + subtype + R"(","object_id":")" + object + "\"" +
                          THRESHOLDS + "}"))
          << type << "/" << subtype;
      words++;
    }
  }
  for (JsonObject entry : reply["conditions"].as<JsonArray>()) {
    const std::string type = entry["type"];
    if (type == "input") {
      EXPECT_TRUE(condition(R"({"type":"input","object_id":"in_1","state":"true"})"));
    } else if (type == "switch") {
      EXPECT_TRUE(condition(R"({"type":"switch","object_id":"relay_1","state":"false"})"));
    } else if (type == "temperature") {
      for (std::string subtype : entry["subtypes"].as<JsonArray>()) {
        EXPECT_TRUE(condition(R"({"type":"temperature","object_id":"temp","temperature_type":")" + subtype + "\"" +
                              THRESHOLDS + "}"))
            << subtype;
        words++;
      }
    } else {
      EXPECT_TRUE(
          condition(R"({"type":")" + type + R"(","conditions":[{"type":"input","object_id":"in_1","state":"true"}]})"))
          << type;
    }
    words++;
  }
  // Every field each type may need: a parser ignores what its type does not read.
  static const char *const CLIMATE_FIELDS = R"(,"climate":"attic","preset":"eco","target":20,)"
                                            R"("on":{"type":"turn_on"},"off":{"type":"turn_off"})";
  for (JsonObject entry : reply["actions"].as<JsonArray>()) {
    const std::string type = entry["type"];
    if (entry["subtypes"].size() == 0) {
      EXPECT_TRUE(action(R"({"source":")" + type + R"(","delay_ms":1})")) << type;
      words++;
    }
    for (std::string subtype : entry["subtypes"].as<JsonArray>()) {
      const std::string fields = type == "climate" ? CLIMATE_FIELDS : R"(,"object_id":"relay_1")";
      EXPECT_TRUE(action(R"({"source":")" + type + R"(","type":")" + subtype + "\"" + fields + "}"))
          << type << "/" << subtype;
      words++;
    }
  }
  for (std::string preset : reply["cron_presets"].as<JsonArray>()) {
    EXPECT_TRUE(trigger(R"({"source":"cron","cron":"0 * * * * *","cron_preset":")" + preset + "\"}")) << preset;
    words++;
  }
  // Every word above was checked, not an empty schema.
  EXPECT_EQ(words, 38);
  EXPECT_EQ(reply["name_max_length"].as<size_t>(), automations::NAME_MAX_LENGTH);
}

// The issue's pump, with a switch in its condition: what goes in comes back, created and replaced,
// and each save starts it with what its condition says.
static const char *const PUMP =
    R"({"name":"Pump","enabled":true,"mode":"restart","triggers":[{"source":"condition"}],)"
    R"("condition":{"type":"or","conditions":[{"type":"input","object_id":"in_1","state":"true"},)"
    R"({"type":"switch","object_id":"relay_1","state":"true"}]},)"
    R"("actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],)"
    R"("else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})";

TEST_F(Editor, SaveRoundTripsAConditionTrigger) {
  entities().relay1.publish_state(false);
  entities().in1.publish_state(false);
  const uint32_t id = this->create(PUMP);
  ASSERT_GT(id, 0u);
  std::string expected = PUMP;
  expected.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  EXPECT_EQ(this->get("get?id=" + std::to_string(id)).body, expected);
  EXPECT_FALSE(entities().relay1.state);

  // NOT in_1 OR NOT relay_1: in_1 stays off, so the result holds at true and the update's start
  // turns relay_1 on once. Flipping the switch alone would make relay_1 = NOT relay_1.
  std::string flipped = expected;
  flipped.replace(flipped.find(R"("object_id":"in_1","state":"true")"), 33, R"("object_id":"in_1","state":"false")");
  flipped.replace(flipped.find(R"("object_id":"relay_1","state":"true")"), 36,
                  R"("object_id":"relay_1","state":"false")");
  Reply reply = this->post("save", flipped);
  ASSERT_EQ(reply.code, 200) << reply.body;
  EXPECT_EQ(reply.message(), "Automation updated");
  EXPECT_EQ(this->get("get?id=" + std::to_string(id)).body, flipped);
  EXPECT_TRUE(entities().relay1.state);
  entities().relay1.publish_state(false);
}

TEST_F(Editor, SaveRefusesAConditionTriggerWithNoCondition) {
  static const char *const BARE =
      R"({"name":"Bare","triggers":[{"source":"condition"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  Reply reply = this->post("save", BARE);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Trigger 1: no condition to watch");
  EXPECT_TRUE(this->files().empty());

  const uint32_t id = this->create(PUMP);
  ASSERT_GT(id, 0u);
  std::string stripped = BARE;
  stripped.replace(1, 0, "\"id\":" + std::to_string(id) + ",");
  reply = this->post("save", stripped);
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Trigger 1: no condition to watch");
  EXPECT_EQ(this->get("get?id=" + std::to_string(id))["name"].as<std::string>(), "Pump");
  entities().relay1.publish_state(false);
}

// --- run now ---

// Relay 1 on, five seconds, off again; behind a condition that is false while In 1 is off.
static const char *const PULSE = R"({"name":"Pulse %s","enabled":%s,"mode":"%s",)"
                                 R"("triggers":[{"source":"input","type":"press","object_id":"in_1"}],)"
                                 R"("condition":{"type":"input","object_id":"in_1","state":"true"},)"
                                 R"("actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"},)"
                                 R"({"source":"delay","delay_ms":5000},)"
                                 R"({"source":"switch","type":"turn_off","object_id":"relay_1"}]})";

static std::string pulse(const char *mode, bool enabled = true) {
  char buf[640];
  snprintf(buf, sizeof(buf), PULSE, mode, enabled ? "true" : "false", mode);
  return buf;
}

TEST_F(Editor, RunPlaysTheActionsWhateverTheConditionAndTheListSaysSo) {
  entities().in1.publish_state(false);
  entities().relay1.publish_state(false);
  // Disabled as well: a run now is not a trigger.
  const uint32_t id = this->create(pulse("single", false).c_str());
  ASSERT_GT(id, 0u);
  const std::string run = "run?id=" + std::to_string(id);

  this->engine->uptime = 1000;
  Reply reply = this->post(run);
  ASSERT_EQ(reply.code, 200) << reply.body;
  EXPECT_TRUE(reply["success"].as<bool>());
  EXPECT_EQ(reply.message(), "Automation started");
  EXPECT_TRUE(entities().relay1.state);

  this->engine->uptime = 66999;
  Reply list = this->get("list");
  JsonObject row = list["automations"][0];
  EXPECT_TRUE(row["running"].as<bool>());
  EXPECT_EQ(row["last_run_s"].as<int>(), 65);

  // Single mode: one run at a time, and the refusal says why.
  reply = this->post(run);
  EXPECT_EQ(reply.code, 409);
  EXPECT_EQ(reply.error(), "Automation is already running");
  EXPECT_EQ(this->get("list")["automations"][0]["last_run_s"].as<int>(), 65);
}

// A rule that follows its condition runs the branch the condition gives now, not its actions.
TEST_F(Editor, RunPlaysTheBranchAConditionRuleFollows) {
  entities().in1.publish_state(false);
  const uint32_t id = this->create(
      R"({"name":"Follow In 1","triggers":[{"source":"condition"}],"condition":{"type":"input","object_id":"in_1"},)"
      R"("actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],)"
      R"("else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})");
  ASSERT_GT(id, 0u);
  const std::string run = "run?id=" + std::to_string(id);
  entities().relay1.publish_state(true);  // moved from elsewhere
  ASSERT_EQ(this->post(run).code, 200);
  EXPECT_FALSE(entities().relay1.state);

  entities().in1.publish_state(true);
  EXPECT_TRUE(entities().relay1.state);
  entities().relay1.publish_state(false);
  ASSERT_EQ(this->post(run).code, 200);
  EXPECT_TRUE(entities().relay1.state);
  entities().in1.publish_state(false);
  entities().relay1.publish_state(false);
}

TEST_F(Editor, ARunThatEndsAtOnceIsNotRunningButHasRun) {
  entities().relay1.publish_state(false);
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  this->engine->uptime = 2000;
  EXPECT_EQ(this->post("run?id=" + std::to_string(id)).code, 200);
  EXPECT_TRUE(entities().relay1.state);
  Reply list = this->get("list");
  JsonObject row = list["automations"][0];
  EXPECT_FALSE(row["running"].as<bool>());
  EXPECT_EQ(row["last_run_s"].as<int>(), 0);

  // A stamp ahead of the clock reads as just now, not as 136 years.
  this->engine->uptime = 1000;
  Reply behind = this->get("list");
  EXPECT_EQ(behind["automations"][0]["last_run_s"].as<int>(), 0);
}

TEST_F(Editor, RunFollowsTheRulesMode) {
  const std::string restart = "run?id=" + std::to_string(this->create(pulse("restart").c_str()));
  EXPECT_EQ(this->post(restart).code, 200);
  EXPECT_EQ(this->post(restart).code, 200);

  const std::string parallel = "run?id=" + std::to_string(this->create(pulse("parallel").c_str()));
  for (int i = 0; i < 8; i++)
    EXPECT_EQ(this->post(parallel).code, 200) << i;
  Reply reply = this->post(parallel);
  EXPECT_EQ(reply.code, 409);
  EXPECT_EQ(reply.error(), "Automation is already running 8 copies");
}

TEST_F(Editor, RunNeedsARuleThatIsThereAndBuilt) {
  Reply reply = this->post("run?id=99");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
  reply = this->post("run");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Missing id parameter");
  reply = this->post("run?id=0");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Invalid id parameter");

  // A rule whose thermostat went away is listed, and cannot run until it is back.
  add_thermostat("Living room");
  const uint32_t id = this->create(ECO_AT_STARTUP);
  ASSERT_GT(id, 0u);
  ASSERT_TRUE(hub().remove("living-room").ok);
  reply = this->post("run?id=" + std::to_string(id));
  EXPECT_EQ(reply.code, 409);
  EXPECT_EQ(reply.error(), R"(Automation cannot run: Action 1: thermostat "living-room" not found)");
  Reply list = this->get("list");
  JsonObject row = list["automations"][0];
  EXPECT_FALSE(row["running"].as<bool>());
  EXPECT_TRUE(row["last_run_s"].isNull());
}

// An engine that failed after boot refuses every change; a run is one.
TEST_F(Editor, RunOnAFailedEngineSaysSo) {
  entities().relay1.publish_state(false);
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_GT(id, 0u);
  this->engine->mark_failed();
  Reply reply = this->post("run?id=" + std::to_string(id));
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Failed to run automation");
  EXPECT_FALSE(entities().relay1.state);
}

TEST_F(Editor, RebootAnswersFirst) {
  Reply reply = this->post("reboot");
  EXPECT_EQ(reply.code, 200);
  EXPECT_EQ(reply.message(), "Rebooting device...");
  EXPECT_EQ(this->editor->reboots, 1);
}

// --- what a page on another site may do with the browser's cached credentials ---

TEST_F(Editor, RefusesACrossSiteSaveAndKeepsTheRules) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_NE(id, 0u);
  const size_t before = this->files().size();

  Reply reply = this->call(HTTP_POST, "save", FAN, "application/json", "http://evil.example");
  EXPECT_TRUE(reply.claimed);
  EXPECT_EQ(reply.code, 403);
  EXPECT_EQ(reply.type, "text/plain");
  EXPECT_EQ(reply.body, "Cross-origin request refused");
  EXPECT_EQ(this->files().size(), before);
  Reply list = this->get("list");
  ASSERT_EQ(list["automations"].size(), 1u);
  EXPECT_EQ(list["automations"][0]["id"].as<uint32_t>(), id);
}

TEST_F(Editor, RefusesACrossSiteDeleteRunAndReboot) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_NE(id, 0u);
  entities().relay1.publish_state(false);

  Reply run = this->call(HTTP_POST, "run?id=" + std::to_string(id), "", "application/json", "http://evil.example");
  EXPECT_EQ(run.code, 403);
  EXPECT_FALSE(entities().relay1.state);

  Reply removed =
      this->call(HTTP_POST, "delete?id=" + std::to_string(id), "", "application/json", "http://evil.example");
  EXPECT_EQ(removed.code, 403);
  EXPECT_EQ(this->get("list")["automations"].size(), 1u);

  Reply reboot = this->call(HTTP_POST, "reboot", "", "application/json", "http://evil.example");
  EXPECT_EQ(reboot.code, 403);
  EXPECT_EQ(this->editor->reboots, 0);
}

TEST_F(Editor, ServesTheDevicesOwnPage) {
  Reply reply = this->call(HTTP_POST, "save", PORCH_LIGHT, "application/json", "http://device.local");
  EXPECT_EQ(reply.code, 200);
  EXPECT_EQ(this->get("list")["automations"].size(), 1u);
}

}  // namespace esphome::web_automation_editor::testing
