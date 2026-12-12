#include "common.h"

// The rule list belongs to the loop task: a lambda may call add_automation() or
// remove_automation() there, and either reallocates the vector these routes walk. A request
// arrives on the HTTP server's own task, so every route that touches the list reads it there.
// Get, save, run and delete hand their whole read -- and whatever they decide from it -- over in
// one job; the list and the export take the ids in one job and the rules in the jobs after it,
// leaving out a rule gone meanwhile.
namespace esphome::web_automation_editor::testing {

TEST_F(Editor, EveryRuleRouteGoesOverToTheLoopTask) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_NE(id, 0u);
  const std::string one = "get?id=" + std::to_string(id);
  const std::string gone = "delete?id=" + std::to_string(id);

  struct Call {
    const char *what;
    std::function<Reply()> run;
    int jobs;
  };
  // Save and delete last: each leaves the list a rule different from the one before it. The list
  // and the export take the ids in one job and the rules, a few at a time, in the next.
  // clang-format off
  const std::vector<Call> calls = {
      {"list", [&] { return this->get("list"); }, 2},
      {"get", [&] { return this->get(one); }, 1},
      {"export", [&] { return this->get("export"); }, 2},
      {"run", [&] { return this->post("run?id=" + std::to_string(id)); }, 1},
      {"save", [&] { return this->post("save", FAN); }, 1},
      {"delete", [&] { return this->post(gone); }, 1},
  };
  // clang-format on
  for (const Call &call : calls) {
    this->engine->jobs = 0;
    Reply reply = call.run();
    EXPECT_EQ(reply.code, 200) << call.what << ": " << reply.body;
    EXPECT_EQ(this->engine->jobs, call.jobs) << call.what << " read the rule list on the server task";
  }
}

// The routes that answer from what the build already fixed: App's entity lists and a string
// literal. Nothing there is the rules', and holding the loop up for them would be a cost for no
// reason -- the editor polls entities alongside the list. The thermostats in `entities` are the
// hub's, and go over to the loop task in one job of the hub's own.
TEST_F(Editor, TheRoutesThatTouchNoRuleStayOnTheServerTask) {
  for (const char *route : {"entities", "schema", "ping"}) {
    this->engine->jobs = 0;
    hub().jobs = 0;
    EXPECT_EQ(this->get(route).code, 200) << route;
    EXPECT_EQ(this->engine->jobs, 0) << route << " went over to the loop task for nothing";
    EXPECT_EQ(hub().jobs, std::string(route) == "entities" ? 1 : 0) << route;
  }
}

TEST_F(Editor, EntitiesAnswersBusyWhenTheLoopNeverTakesTheThermostats) {
  hub().loop_busy = true;
  Reply reply = this->get("entities");
  EXPECT_EQ(reply.code, 503);
  EXPECT_EQ(reply.error(), "Device busy");
}

// 503, not the 500 an unknown status turns into on ESP-IDF: nothing was read or written, and
// the call can simply be made again.
TEST_F(Editor, ALoopThatNeverTakesTheJobAnswersBusyAndChangesNothing) {
  const uint32_t id = this->create(PORCH_LIGHT);
  ASSERT_NE(id, 0u);
  const size_t files_before = this->files().size();
  entities().relay1.publish_state(false);

  this->engine->loop_busy = true;
  // clang-format off
  const std::vector<std::pair<const char *, std::function<Reply()>>> calls = {
      {"list", [&] { return this->get("list"); }},
      {"get", [&] { return this->get("get?id=" + std::to_string(id)); }},
      {"export", [&] { return this->get("export"); }},
      {"run", [&] { return this->post("run?id=" + std::to_string(id)); }},
      {"save", [&] { return this->post("save", FAN); }},
      {"delete", [&] { return this->post("delete?id=" + std::to_string(id)); }},
  };
  // clang-format on
  for (const auto &call : calls) {
    Reply reply = call.second();
    EXPECT_EQ(reply.code, 503) << call.first << ": " << reply.body;
    EXPECT_EQ(reply.error(), "Device busy") << call.first;
  }
  this->engine->loop_busy = false;

  // Refused, not half done: the rule, its file and the rest of the list are as they were, and
  // the rule did not run.
  EXPECT_EQ(this->engine->configs().size(), 1u);
  EXPECT_FALSE(entities().relay1.state);
  EXPECT_EQ(this->files().size(), files_before);
  EXPECT_EQ(this->get("get?id=" + std::to_string(id)).code, 200);
}

// A 404 raised inside the job is the job's answer, not the loop failing to run it.
TEST_F(Editor, AMissingRuleFoundOnTheLoopTaskKeepsItsOwnStatus) {
  Reply reply = this->get("get?id=404");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
  reply = this->post("delete?id=404");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
  reply = this->post("run?id=404");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Automation not found");
}

}  // namespace esphome::web_automation_editor::testing
