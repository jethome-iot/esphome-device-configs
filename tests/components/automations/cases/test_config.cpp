#include "common.h"
#include <memory>
#include <type_traits>
#include <utility>

namespace esphome::automations::testing {

// The scheduler reads UINT32_MAX as "never run", so a delay stops one below it.
static constexpr uint32_t MAX_DELAY_MS = 4294967294u;

// --- Moves ---

// A rule is handed on by moving it, loaded and saved alike; a copy of a large condition tree or of
// a vector's elements on the way is one more of it on a heap that may not have it (#402).
static_assert(std::is_nothrow_move_constructible_v<TriggerConfig>);
static_assert(std::is_nothrow_move_constructible_v<ConditionConfig>);
static_assert(std::is_nothrow_move_constructible_v<ActionConfig>);
static_assert(std::is_nothrow_move_assignable_v<ConditionConfig>);

TEST(AutomationConfig, AMoveTakesTheConditionTreeAlong) {
  AutomationConfig config;
  config.condition.type = ConditionType::AND;
  config.condition.sub_conditions.resize(3);
  const ConditionConfig *tree = config.condition.sub_conditions.data();

  AutomationConfig moved = std::move(config);
  ASSERT_EQ(moved.condition.sub_conditions.size(), 3u);
  EXPECT_EQ(moved.condition.sub_conditions.data(), tree);

  AutomationConfig assigned;
  assigned = std::move(moved);
  EXPECT_EQ(assigned.condition.sub_conditions.data(), tree);
}

// --- Triggers ---

TEST(TriggerConfig, InputTriggerHashesTheObjectId) {
  TriggerConfig t;
  ASSERT_TRUE(load(R"({"source":"input","type":"press","object_id":"in_1"})", t));
  EXPECT_EQ(t.source, SourceTrigger::INPUT);
  EXPECT_EQ(t.params.input.type, TypesInputTrigger::PRESS);
  EXPECT_EQ(t.params.input.input_id, fnv1_hash("in_1"));
}

TEST(TriggerConfig, SerializesTheObjectIdOfARegisteredEntity) {
  entities();
  TriggerConfig t;
  ASSERT_TRUE(load(R"({"source":"switch","type":"turn_on","object_id":"relay_1"})", t));
  EXPECT_EQ(dump(t), R"({"source":"switch","type":"turn_on","object_id":"relay_1"})");
}

TEST(TriggerConfig, SerializesAnUnknownEntityAsEmpty) {
  entities();
  TriggerConfig t;
  ASSERT_TRUE(load(R"({"source":"input","type":"press","object_id":"no_such_input"})", t));
  EXPECT_EQ(dump(t), R"({"source":"input","type":"press","object_id":""})");
}

TEST(TriggerConfig, TemperatureCarriesThresholds) {
  TriggerConfig below;
  ASSERT_TRUE(load(R"({"source":"temperature","type":"below","object_id":"temp","threshold":18.5})", below));
  EXPECT_EQ(below.params.temperature.type, TypesTemperatureTrigger::BELOW);
  EXPECT_FLOAT_EQ(below.params.temperature.threshold, 18.5f);

  TriggerConfig range;
  ASSERT_TRUE(load(
      R"({"source":"temperature","type":"range","object_id":"temp","min_threshold":10,"max_threshold":20})", range));
  EXPECT_EQ(range.params.temperature.type, TypesTemperatureTrigger::RANGE);
  EXPECT_FLOAT_EQ(range.params.temperature.min_threshold, 10.0f);
  EXPECT_FLOAT_EQ(range.params.temperature.max_threshold, 20.0f);
}

TEST(TriggerConfig, TemperatureNeedsItsThresholds) {
  TriggerConfig t;
  EXPECT_FALSE(load(R"({"source":"temperature","type":"below","object_id":"temp"})", t));
  EXPECT_FALSE(load(R"({"source":"temperature","type":"above","object_id":"temp","treshold":25})", t));
  EXPECT_FALSE(load(R"({"source":"temperature","type":"range","object_id":"temp","min_threshold":10})", t));
  EXPECT_FALSE(load(R"({"source":"temperature","type":"above","object_id":"temp","threshold":"hot"})", t));
  EXPECT_FALSE(
      load(R"({"source":"temperature","type":"range","object_id":"temp","min_threshold":20,"max_threshold":10})", t));
}

TEST(TriggerConfig, StartupNeedsNothingElse) {
  TriggerConfig t;
  ASSERT_TRUE(load(R"({"source":"startup"})", t));
  EXPECT_EQ(t.source, SourceTrigger::STARTUP);
  EXPECT_EQ(dump(t), R"({"source":"startup"})");
}

TEST(TriggerConfig, ConditionNeedsNothingElse) {
  TriggerConfig t;
  ASSERT_TRUE(load(R"({"source":"condition"})", t));
  EXPECT_EQ(t.source, SourceTrigger::CONDITION);
  EXPECT_EQ(dump(t), R"({"source":"condition"})");
}

TEST(TriggerConfig, RefusesWordsItDoesNotKnow) {
  TriggerConfig t;
  EXPECT_FALSE(load(R"({"source":"conditon"})", t));
  EXPECT_FALSE(load(R"({"source":"Condition"})", t));
  EXPECT_FALSE(load(R"({"type":"press","object_id":"in_1"})", t));
  EXPECT_FALSE(load(R"({"source":"inupt","type":"press","object_id":"in_1"})", t));
  EXPECT_FALSE(load(R"({"source":"input","type":"pres","object_id":"in_1"})", t));
  EXPECT_FALSE(load(R"({"source":"input","type":"none","object_id":"in_1"})", t));
  EXPECT_FALSE(load(R"({"source":"temperature","type":"between","object_id":"temp"})", t));
}

// --- Conditions ---

TEST(ConditionConfig, InputStateDefaultsToTrue) {
  ConditionConfig c;
  ASSERT_TRUE(load(R"({"type":"input","object_id":"in_2"})", c));
  EXPECT_EQ(c.type, ConditionType::INPUT);
  EXPECT_EQ(c.sensor_id, fnv1_hash("in_2"));
  EXPECT_EQ(c.state, InputConditionState::TRUE);

  ASSERT_TRUE(load(R"({"type":"input","object_id":"in_2","state":"false"})", c));
  EXPECT_EQ(c.state, InputConditionState::FALSE);
}

TEST(ConditionConfig, SwitchReadsLikeAnInput) {
  entities();
  ConditionConfig c;
  ASSERT_TRUE(load(R"({"type":"switch","object_id":"relay_1"})", c));
  EXPECT_EQ(c.type, ConditionType::SWITCH);
  EXPECT_EQ(c.sensor_id, fnv1_hash("relay_1"));
  EXPECT_EQ(c.state, InputConditionState::TRUE);
  EXPECT_EQ(dump(c), R"({"type":"switch","object_id":"relay_1","state":"true"})");

  ASSERT_TRUE(load(R"({"type":"switch","object_id":"relay_2","state":"false"})", c));
  EXPECT_EQ(c.state, InputConditionState::FALSE);
  EXPECT_EQ(dump(c), R"({"type":"switch","object_id":"relay_2","state":"false"})");
}

// A config switch is the device's own setting: no rule reads it, so it serializes as one that
// is not there.
TEST(ConditionConfig, SwitchSerializesAConfigSwitchAsEmpty) {
  entities();
  ConditionConfig c;
  ASSERT_TRUE(load(R"({"type":"switch","object_id":"config_switch","state":"true"})", c));
  EXPECT_EQ(dump(c), R"({"type":"switch","object_id":"","state":"true"})");
}

TEST(ConditionConfig, SwitchRefusesWordsItDoesNotKnow) {
  ConditionConfig c;
  EXPECT_FALSE(load(R"({"type":"swich","object_id":"relay_1","state":"true"})", c));
  EXPECT_FALSE(load(R"({"type":"Switch","object_id":"relay_1","state":"true"})", c));
  EXPECT_FALSE(load(R"({"type":"switch","object_id":"relay_1","state":"on"})", c));
}

TEST(ConditionConfig, GroupsNest) {
  ConditionConfig c;
  ASSERT_TRUE(load(R"({"type":"and","conditions":[
      {"type":"input","object_id":"in_2"},
      {"type":"or","conditions":[
        {"type":"temperature","object_id":"temp","temperature_type":"above","threshold":25},
        {"type":"temperature","object_id":"temp","temperature_type":"range","min_threshold":1,"max_threshold":2}]}]})",
                   c));
  ASSERT_EQ(c.sub_conditions.size(), 2u);
  EXPECT_EQ(c.sub_conditions[1].type, ConditionType::OR);
  ASSERT_EQ(c.sub_conditions[1].sub_conditions.size(), 2u);
  EXPECT_FLOAT_EQ(c.sub_conditions[1].sub_conditions[0].threshold, 25.0f);
  EXPECT_FLOAT_EQ(c.sub_conditions[1].sub_conditions[1].max_threshold, 2.0f);
}

TEST(ConditionConfig, RefusesAnEmptyGroup) {
  ConditionConfig c;
  EXPECT_FALSE(load(R"({"type":"and"})", c));
  EXPECT_FALSE(load(R"({"type":"or","conditions":[]})", c));
}

TEST(ConditionConfig, RefusesABrokenMember) {
  ConditionConfig c;
  EXPECT_FALSE(load(R"({"type":"xor","conditions":[{"type":"input","object_id":"in_2"},{"type":"tempratur"}]})", c));
}

TEST(ConditionConfig, TemperatureNeedsAKnownTypeAndItsThresholds) {
  ConditionConfig c;
  EXPECT_FALSE(load(R"({"type":"temperature","object_id":"temp"})", c));
  EXPECT_FALSE(load(R"({"type":"temperature","object_id":"temp","temperature_type":"none"})", c));
  EXPECT_FALSE(load(R"({"type":"temperature","object_id":"temp","temperature_type":"below"})", c));
  EXPECT_FALSE(load(R"({"type":"temperature","object_id":"temp","temperature_type":"range","max_threshold":20})", c));
  EXPECT_FALSE(load(
      R"({"type":"temperature","object_id":"temp","temperature_type":"range","min_threshold":20,"max_threshold":10})",
      c));
}

// --- Actions ---

TEST(ActionConfig, DelayReadsEitherUnitAndWritesMilliseconds) {
  ActionConfig a;
  ASSERT_TRUE(load(R"({"source":"delay","delay_ms":900})", a));
  EXPECT_EQ(a.params.delay.delay_ms, 900u);
  EXPECT_EQ(dump(a), R"({"source":"delay","delay_ms":900})");

  ASSERT_TRUE(load(R"({"source":"delay","delay_s":5})", a));
  EXPECT_EQ(a.params.delay.delay_ms, 5000u);
  EXPECT_EQ(dump(a), R"({"source":"delay","delay_ms":5000})");
}

TEST(ActionConfig, DelayNeedsOneOfItsUnits) {
  ActionConfig a;
  EXPECT_FALSE(load(R"({"source":"delay"})", a));
  EXPECT_FALSE(load(R"({"source":"delay","delay_mz":500})", a));
  EXPECT_FALSE(load(R"({"source":"delay","delay_ms":"later"})", a));
  EXPECT_FALSE(load(R"({"source":"delay","delay_s":true})", a));
}

TEST(ActionConfig, DelayClampsToWhatTheSchedulerTakes) {
  ActionConfig a;
  ASSERT_TRUE(load(R"({"source":"delay","delay_s":5000000})", a));
  EXPECT_EQ(a.params.delay.delay_ms, MAX_DELAY_MS);
  ASSERT_TRUE(load(R"({"source":"delay","delay_ms":4294967295})", a));
  EXPECT_EQ(a.params.delay.delay_ms, MAX_DELAY_MS);
  ASSERT_TRUE(load(R"({"source":"delay","delay_ms":-5})", a));
  EXPECT_EQ(a.params.delay.delay_ms, 0u);
}

TEST(ActionConfig, InvertIsWrittenOnlyForFollow) {
  entities();
  ActionConfig a;
  ASSERT_TRUE(load(R"({"source":"switch","type":"follow","object_id":"relay_2","invert":true})", a));
  EXPECT_TRUE(a.params.switch_action.invert);
  EXPECT_EQ(dump(a), R"({"source":"switch","type":"follow","object_id":"relay_2","invert":true})");

  ASSERT_TRUE(load(R"({"source":"switch","type":"toggle","object_id":"relay_2","invert":true})", a));
  EXPECT_EQ(dump(a), R"({"source":"switch","type":"toggle","object_id":"relay_2"})");
}

TEST(ActionConfig, RefusesWordsItDoesNotKnow) {
  ActionConfig a;
  EXPECT_FALSE(load(R"({"type":"toggle","object_id":"relay_1"})", a));
  EXPECT_FALSE(load(R"({"source":"relay","type":"toggle","object_id":"relay_1"})", a));
  EXPECT_FALSE(load(R"({"source":"switch","type":"tugle","object_id":"relay_1"})", a));
}

// --- Whole rules ---

static const char *const RULE = R"({"id":7,"name":"Cond","enabled":true,"mode":"restart",
  "triggers":[{"source":"input","type":"press","object_id":"in_1"}],
  "condition":{"type":"input","object_id":"in_2","state":"true"},
  "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
  "else_actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})";

TEST(AutomationConfig, RoundTripsARule) {
  entities();
  AutomationConfig c;
  ASSERT_TRUE(load(RULE, c));
  EXPECT_EQ(c.id, 7u);
  EXPECT_EQ(c.name, "Cond");
  EXPECT_TRUE(c.enabled);
  EXPECT_EQ(c.mode, AutomationMode::RESTART);
  ASSERT_EQ(c.triggers.size(), 1u);
  EXPECT_TRUE(c.condition.is_valid());
  ASSERT_EQ(c.actions.size(), 1u);
  ASSERT_EQ(c.else_actions.size(), 1u);

  AutomationConfig again;
  ASSERT_TRUE(load(dump(c).c_str(), again));
  EXPECT_EQ(dump(again), dump(c));
}

// An interlock: In 1 turns relay 2 on only while relay 1 is off.
static const char *const INTERLOCK = R"({"id":4,"name":"Interlock","enabled":true,"mode":"single",
  "triggers":[{"source":"input","type":"press","object_id":"in_1"}],
  "condition":{"type":"and","conditions":[{"type":"input","object_id":"in_2","state":"false"},
                                          {"type":"switch","object_id":"relay_1","state":"false"}]},
  "actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})";

TEST(AutomationConfig, RoundTripsASwitchCondition) {
  entities();
  AutomationConfig c;
  ASSERT_TRUE(load(INTERLOCK, c));
  ASSERT_EQ(c.condition.sub_conditions.size(), 2u);
  EXPECT_EQ(c.condition.sub_conditions[1].type, ConditionType::SWITCH);

  AutomationConfig again;
  ASSERT_TRUE(load(dump(c).c_str(), again));
  EXPECT_EQ(dump(again), dump(c));
  EXPECT_NE(dump(c).find(R"({"type":"switch","object_id":"relay_1","state":"false"})"), std::string::npos);
}

// The issue's example, with a switch read the way a latch reads the relay it drives.
static const char *const PUMP = R"({"id":3,"name":"Pump","enabled":true,"mode":"restart",
  "triggers":[{"source":"condition"}],
  "condition":{"type":"or","conditions":[
    {"type":"and","conditions":[{"type":"input","object_id":"in_1","state":"true"},
                                {"type":"switch","object_id":"relay_1","state":"true"}]},
    {"type":"input","object_id":"in_2","state":"false"}]},
  "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
  "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})";

TEST(AutomationConfig, RoundTripsAConditionTrigger) {
  entities();
  AutomationConfig c;
  ASSERT_TRUE(load(PUMP, c));
  ASSERT_EQ(c.triggers.size(), 1u);
  EXPECT_EQ(c.triggers[0].source, SourceTrigger::CONDITION);

  AutomationConfig again;
  ASSERT_TRUE(load(dump(c).c_str(), again));
  EXPECT_EQ(dump(again), dump(c));
  EXPECT_NE(dump(c).find(R"("triggers":[{"source":"condition"}])"), std::string::npos);
}

TEST(AutomationConfig, AbsentFieldsTakeTheirDefaults) {
  AutomationConfig c;
  ASSERT_TRUE(load(R"({"name":"Bare","triggers":[{"source":"startup"}]})", c));
  EXPECT_EQ(c.id, 0u);
  EXPECT_TRUE(c.enabled);
  EXPECT_EQ(c.mode, AutomationMode::SINGLE);
  EXPECT_FALSE(c.condition.is_valid());
  EXPECT_TRUE(c.actions.empty());
  EXPECT_TRUE(c.else_actions.empty());
}

TEST(AutomationConfig, ElseActionsAreWrittenOnlyWhenPresent) {
  AutomationConfig c;
  ASSERT_TRUE(load(R"({"name":"Bare","triggers":[{"source":"startup"}]})", c));
  EXPECT_EQ(dump(c),
            R"({"id":0,"name":"Bare","enabled":true,"mode":"single","triggers":[{"source":"startup"}],"actions":[]})");
}

TEST(AutomationConfig, RefusesWhatItCannotKeep) {
  AutomationConfig c;
  EXPECT_FALSE(load(R"({"triggers":[{"source":"startup"}]})", c));
  // A name that is not a string, rather than its text as a name.
  for (const char *name : {"5", "true", R"({"a":"b"})", R"(["a"])"}) {
    AutomationConfig other;
    EXPECT_FALSE(load((R"({"name":)" + std::string(name) + R"(,"triggers":[{"source":"startup"}]})").c_str(), other))
        << name;
    EXPECT_EQ(other.name, "") << name;
  }
  EXPECT_FALSE(load(R"({"name":"X","mode":"twice","triggers":[{"source":"startup"}]})", c));
  EXPECT_FALSE(load(R"({"name":"X","triggers":[{"source":"startup"},{"source":"inupt"}]})", c));
  EXPECT_FALSE(load(R"({"name":"X","triggers":[{"source":"startup"}],"condition":{"type":"and"}})", c));
  EXPECT_FALSE(load(R"({"name":"X","triggers":[{"source":"startup"}],"actions":[{"source":"relay"}]})", c));
}

// --- Limits ---

static const char *const STARTUP = R"({"source":"startup"})";
static const char *const DELAY = R"({"source":"delay","delay_ms":1000})";
static const char *const LEAF = R"({"type":"input","object_id":"in_1"})";

static std::string list(const char *item, size_t count) {
  std::string out = "[";
  for (size_t i = 0; i < count; i++)
    out += std::string(i > 0 ? "," : "") + item;
  return out + "]";
}

static std::string group(const char *type, const std::string &members) {
  return R"({"type":")" + std::string(type) + R"(","conditions":)" + members + "}";
}

// A rule with these lists, each left out when empty.
static std::string many(size_t triggers, size_t actions, size_t else_actions, const std::string &condition = "") {
  std::string json = R"({"name":"Many","triggers":)" + list(STARTUP, triggers);
  if (!condition.empty())
    json += R"(,"condition":)" + condition;
  json += R"(,"actions":)" + list(DELAY, actions);
  if (else_actions > 0)
    json += R"(,"else_actions":)" + list(DELAY, else_actions);
  return json + "}";
}

static bool load_rule(const std::string &json, AutomationConfig &out, std::string *past_limit) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) {
    ADD_FAILURE() << "test JSON does not parse: " << json.substr(0, 80);
    return false;
  }
  return out.deserialize(doc.as<JsonObject>(), past_limit);
}

// At its limit each list loads, in a block of its own size: the one a vector grows into could be
// twice that.
TEST(RuleLimits, EachListLoadsUpToItsLimit) {
  AutomationConfig c;
  std::string past_limit;
  ASSERT_TRUE(load_rule(many(MAX_TRIGGERS, MAX_ACTIONS, MAX_ACTIONS, group("and", list(LEAF, MAX_CONDITIONS - 1))), c,
                        &past_limit));
  EXPECT_EQ(past_limit, "");
  EXPECT_EQ(c.triggers.size(), MAX_TRIGGERS);
  EXPECT_EQ(c.triggers.capacity(), MAX_TRIGGERS);
  EXPECT_EQ(c.actions.size(), MAX_ACTIONS);
  EXPECT_EQ(c.actions.capacity(), MAX_ACTIONS);
  EXPECT_EQ(c.else_actions.size(), MAX_ACTIONS);
  EXPECT_EQ(c.else_actions.capacity(), MAX_ACTIONS);
  EXPECT_EQ(c.condition.sub_conditions.size(), MAX_CONDITIONS - 1);
  EXPECT_EQ(c.condition.sub_conditions.capacity(), MAX_CONDITIONS - 1);
}

// Below the limits too: a vector grown to five holds eight.
TEST(RuleLimits, EachListIsABlockOfItsSize) {
  AutomationConfig c;
  ASSERT_TRUE(load_rule(many(3, 5, 3, group("and", list(LEAF, 3))), c, nullptr));
  EXPECT_EQ(c.triggers.capacity(), 3u);
  EXPECT_EQ(c.actions.capacity(), 5u);
  EXPECT_EQ(c.else_actions.capacity(), 3u);
  EXPECT_EQ(c.condition.sub_conditions.capacity(), 3u);
}

// One past a limit refuses the rule with the limit it passes, before any of it is built, so a rule
// past them asks the heap for nothing.
TEST(RuleLimits, OnePastALimitRefusesTheRuleBeforeItIsBuilt) {
  struct Case {
    std::string json;
    const char *reason;
  };
  const std::vector<Case> cases = {
      {many(MAX_TRIGGERS + 1, 1, 0), "More than 64 triggers"},
      {many(1, MAX_ACTIONS + 1, 0), "More than 128 actions"},
      {many(1, 1, MAX_ACTIONS + 1), "More than 128 else actions"},
      {many(1, 1, 0, group("or", list(LEAF, MAX_CONDITIONS))), "More than 64 conditions"},
  };
  for (const Case &c : cases) {
    AutomationConfig config;
    std::string past_limit;
    EXPECT_FALSE(load_rule(c.json, config, &past_limit)) << c.reason;
    EXPECT_EQ(past_limit, c.reason);
    EXPECT_EQ(config.name, "") << c.reason;
    EXPECT_EQ(config.triggers.capacity(), 0u) << c.reason;
    EXPECT_EQ(config.actions.capacity(), 0u) << c.reason;
    EXPECT_EQ(config.else_actions.capacity(), 0u) << c.reason;
    EXPECT_EQ(config.condition.sub_conditions.capacity(), 0u) << c.reason;
    // Without a place for the reason it is refused all the same.
    AutomationConfig quiet;
    EXPECT_FALSE(load_rule(c.json, quiet, nullptr)) << c.reason;
  }
  // The limits were written for the numbers in these reasons.
  static_assert(MAX_TRIGGERS == 64 && MAX_ACTIONS == 128 && MAX_CONDITIONS == 64);
}

// Every condition of the tree counts, the groups too, at any depth; a refusal for any other reason
// gives none.
TEST(RuleLimits, EveryConditionOfTheTreeCounts) {
  // 1 + (1 + 32) + (1 + 29) = 64.
  const std::string at_limit =
      group("and", "[" + group("or", list(LEAF, 32)) + "," + group("xor", list(LEAF, 29)) + "]");
  const std::string past = group("and", "[" + group("or", list(LEAF, 32)) + "," + group("xor", list(LEAF, 30)) + "]");
  AutomationConfig loaded;
  std::string past_limit;
  EXPECT_TRUE(load_rule(many(1, 1, 0, at_limit), loaded, &past_limit)) << past_limit;
  AutomationConfig refused;
  EXPECT_FALSE(load_rule(many(1, 1, 0, past), refused, &past_limit));
  EXPECT_EQ(past_limit, "More than 64 conditions");

  // A member list on a condition that is not a group builds nothing, so it counts for nothing.
  const std::string stray = R"({"type":"input","object_id":"in_1","conditions":)" + list(LEAF, 100) + "}";
  AutomationConfig leaf;
  past_limit.clear();
  EXPECT_TRUE(load_rule(many(1, 1, 0, stray), leaf, &past_limit)) << past_limit;
  EXPECT_TRUE(leaf.condition.sub_conditions.empty());

  AutomationConfig typo;
  past_limit.clear();
  EXPECT_FALSE(load_rule(R"({"name":"Typo","triggers":[{"source":"inupt"}]})", typo, &past_limit));
  EXPECT_EQ(past_limit, "");
}

// The members of every group in the tree, each in one group's list.
static size_t member_capacity(const ConditionConfig &condition) {
  size_t members = condition.sub_conditions.capacity();
  for (const ConditionConfig &sub : condition.sub_conditions)
    members += member_capacity(sub);
  return members;
}

// What a built config holds that parse_bytes() counts: its lists, its cron fields, its climate
// configs.
static size_t built_bytes(const AutomationConfig &c) {
  size_t bytes = c.triggers.capacity() * sizeof(TriggerConfig) +
                 (c.actions.capacity() + c.else_actions.capacity()) * sizeof(ActionConfig) +
                 member_capacity(c.condition) * sizeof(ConditionConfig);
  for (const TriggerConfig &t : c.triggers)
    bytes += t.cron_seconds.capacity() + t.cron_minutes.capacity() + t.cron_hours.capacity() +
             t.cron_days_of_month.capacity() + t.cron_months.capacity() + t.cron_days_of_week.capacity();
  for (const std::vector<ActionConfig> *branch : {&c.actions, &c.else_actions})
    for (const ActionConfig &a : *branch)
      bytes += a.climate != nullptr ? CLIMATE_ACTION_BYTES : 0;
  return bytes;
}

// The counts on the document are what deserialize() builds, so the block for its lists and the room
// for all of it are known before it asks for any: what it then takes is exactly that with every cron
// field whole, and less with fewer values.
TEST(RuleLimits, TheCountsGiveTheBytesTheConfigTakes) {
  // 1 + (1 + 2) + (1 + 7) = 12 conditions, 11 of them members of a group.
  const std::string tree = group("and", "[" + group("or", list(LEAF, 2)) + "," + group("xor", list(LEAF, 7)) + "]");
  const char *const every_second = R"({"source":"cron","cron":"* * * * * *"})";
  const char *const noon = R"({"source":"cron","cron":"0 0 12 * * *"})";
  const char *const climate = R"({"source":"climate","type":"turn_on","climate":"living-room"})";
  struct Case {
    std::string json;
    size_t triggers, actions, else_actions, conditions, cron_triggers, climate_actions, bytes;
    bool whole;  // every cron field holds its whole range
  };
  const std::vector<Case> cases = {
      {many(9, 5, 3, tree), 9, 5, 3, 12, 0, 0,
       9 * sizeof(TriggerConfig) + 8 * sizeof(ActionConfig) + 11 * sizeof(ConditionConfig), true},
      {many(1, 2, 70), 1, 2, 70, 0, 0, 0, sizeof(TriggerConfig) + 72 * sizeof(ActionConfig), true},
      // A member list on a condition that is not a group builds nothing.
      {many(1, 1, 0, R"({"type":"input","object_id":"in_1","conditions":)" + list(LEAF, 5) + "}"), 1, 1, 0, 1, 0, 0,
       sizeof(TriggerConfig) + sizeof(ActionConfig), true},
      {R"({"name":"Old","trigger":{"source":"startup"},"actions":[{"source":"delay","delay_ms":1000}]})", 1, 1, 0, 0, 0,
       0, sizeof(TriggerConfig) + sizeof(ActionConfig), true},
      {R"({"name":"Old cron","trigger":)" + std::string(every_second) + R"(,"actions":[)" + climate + "]}", 1, 1, 0, 0,
       1, 1, sizeof(TriggerConfig) + CRON_VALUES_MAX + sizeof(ActionConfig) + CLIMATE_ACTION_BYTES, true},
      // Two cron triggers and a startup one; a climate action in each branch and a delay.
      {R"({"name":"Cron","triggers":[)" + std::string(every_second) + "," + every_second + "," + STARTUP +
           R"(],"actions":[)" + climate + "," + DELAY + R"(],"else_actions":[)" + climate + "]}",
       3, 2, 1, 0, 2, 2,
       3 * sizeof(TriggerConfig) + 2 * CRON_VALUES_MAX + 3 * sizeof(ActionConfig) + 2 * CLIMATE_ACTION_BYTES, true},
      // Fewer values than the whole ranges: counted at their most all the same.
      {R"({"name":"Noon","triggers":[)" + std::string(noon) + R"(],"actions":[)" + DELAY + "]}", 1, 1, 0, 0, 1, 0,
       sizeof(TriggerConfig) + CRON_VALUES_MAX + sizeof(ActionConfig), false},
      // `triggers` wins over the older `trigger`, as deserialize() reads them.
      {R"({"name":"Both","trigger":)" + std::string(every_second) + R"(,"triggers":[)" + STARTUP + "," + every_second +
           "," + STARTUP + R"(],"actions":[)" + DELAY + "]}",
       3, 1, 0, 0, 1, 0, 3 * sizeof(TriggerConfig) + CRON_VALUES_MAX + sizeof(ActionConfig), true},
  };
  for (const Case &c : cases) {
    JsonDocument doc;
    ASSERT_EQ(deserializeJson(doc, c.json), DeserializationError::Ok);
    const RuleCounts counts = RuleCounts::of(doc.as<JsonObjectConst>());
    EXPECT_EQ(counts.triggers, c.triggers) << c.json.substr(0, 60);
    EXPECT_EQ(counts.actions, c.actions) << c.json.substr(0, 60);
    EXPECT_EQ(counts.else_actions, c.else_actions) << c.json.substr(0, 60);
    EXPECT_EQ(counts.conditions, c.conditions) << c.json.substr(0, 60);
    EXPECT_EQ(counts.cron_triggers, c.cron_triggers) << c.json.substr(0, 60);
    EXPECT_EQ(counts.climate_actions, c.climate_actions) << c.json.substr(0, 60);
    EXPECT_EQ(counts.parse_bytes(), c.bytes) << c.json.substr(0, 60);
    // The lists alone, which the block holds; the cron fields and the climate configs apart.
    EXPECT_EQ(counts.lists_bytes(),
              c.bytes - c.cron_triggers * CRON_VALUES_MAX - c.climate_actions * CLIMATE_ACTION_BYTES)
        << c.json.substr(0, 60);
    AutomationConfig built;
    ASSERT_TRUE(built.deserialize(doc.as<JsonObject>())) << c.json.substr(0, 60);
    if (c.whole)
      EXPECT_EQ(built_bytes(built), counts.parse_bytes()) << c.json.substr(0, 60);
    else
      EXPECT_LT(built_bytes(built), counts.parse_bytes()) << c.json.substr(0, 60);
  }
  // The six fields at their whole ranges.
  static_assert(CRON_VALUES_MAX == 195);

  // A source that is not a string is no cron trigger and no climate action, in the count as in
  // deserialize(), which refuses it.
  JsonDocument odd;
  ASSERT_EQ(deserializeJson(odd, R"({"name":"Odd","triggers":[{"source":["cron"],"cron":"* * * * * *"}],)"
                                 R"("actions":[{"source":{"climate":1},"climate":"living-room","type":"turn_on"}]})"),
            DeserializationError::Ok);
  const RuleCounts odd_counts = RuleCounts::of(odd.as<JsonObjectConst>());
  EXPECT_EQ(odd_counts.cron_triggers, 0u);
  EXPECT_EQ(odd_counts.climate_actions, 0u);
  AutomationConfig refused;
  EXPECT_FALSE(refused.deserialize(odd.as<JsonObject>()));
}

// Counts what an allocation asks for; stored in the block it serves, so it asks for no less than
// make_shared's own allocator, which is empty.
template<class T> struct CountingAllocator {
  using value_type = T;
  size_t *asked;
  explicit CountingAllocator(size_t *asked) : asked(asked) {}
  template<class U> CountingAllocator(const CountingAllocator<U> &other) : asked(other.asked) {}
  T *allocate(size_t n) {
    *this->asked += n * sizeof(T);
    return std::allocator<T>().allocate(n);
  }
  void deallocate(T *p, size_t n) { std::allocator<T>().deallocate(p, n); }
  template<class U> bool operator==(const CountingAllocator<U> &other) const { return this->asked == other.asked; }
  template<class U> bool operator!=(const CountingAllocator<U> &other) const { return this->asked != other.asked; }
};

// A climate action's config shares its block with its count: the block asked for is within
// CLIMATE_ACTION_BYTES, the count's words with it.
TEST(RuleLimits, AClimateConfigAndItsCountFitTheirBytes) {
  size_t asked = 0;
  {
    auto shared = std::allocate_shared<ClimateActionConfig>(CountingAllocator<ClimateActionConfig>(&asked));
    ASSERT_NE(shared, nullptr);
  }
  EXPECT_GT(asked, sizeof(ClimateActionConfig));
  EXPECT_LE(asked, CLIMATE_ACTION_BYTES);
}

// A config counts as the document serialize() writes of it, each list and what its elements hold
// (#463).
TEST(RuleLimits, AConfigCountsAsItsDocument) {
  std::vector<AutomationConfig> configs;
  for (const std::string &json : {
           many(3, 5, 2, group("and", "[" + group("or", list(LEAF, 4)) + "," + std::string(LEAF) + "]")),
           std::string(R"({"name":"Mixed","triggers":[{"source":"cron","cron":"0 * * * * *"},{"source":"startup"},)"
                       R"({"source":"cron","cron":"* * * * * *"}],"actions":[{"source":"climate","type":"turn_on",)"
                       R"("climate":"attic"},{"source":"delay","delay_ms":1}],"else_actions":[{"source":"climate",)"
                       R"("type":"turn_off","climate":"attic"}]})"),
           std::string(R"({"name":"Bare","triggers":[{"source":"startup"}]})"),
       }) {
    JsonDocument doc;
    ASSERT_EQ(deserializeJson(doc, json), DeserializationError::Ok);
    configs.emplace_back();
    ASSERT_TRUE(configs.back().deserialize(doc.as<JsonObject>())) << json.substr(0, 60);
  }
  // Members a lambda leaves on a condition that is no group, or on a root with no type, are not
  // written, so they are not counted either.
  const ConditionConfig leaf = configs.front().condition.sub_conditions.back();
  ConditionConfig stray = leaf;
  stray.sub_conditions.assign(MAX_CONDITIONS + 1, leaf);
  AutomationConfig odd = configs.back();
  odd.condition = stray;
  configs.push_back(odd);
  odd.condition.type = ConditionType::AND;
  odd.condition.sub_conditions = {stray, leaf};
  configs.push_back(odd);
  odd.condition.type = ConditionType::NONE;
  configs.push_back(odd);

  for (const AutomationConfig &config : configs) {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    config.serialize(obj);
    const RuleCounts read = RuleCounts::of(doc.as<JsonObjectConst>());
    const RuleCounts built = RuleCounts::of(config);
    const std::string label = config.name + " " + std::to_string(read.conditions);
    EXPECT_EQ(built.triggers, read.triggers) << label;
    EXPECT_EQ(built.actions, read.actions) << label;
    EXPECT_EQ(built.else_actions, read.else_actions) << label;
    EXPECT_EQ(built.conditions, read.conditions) << label;
    EXPECT_EQ(built.cron_triggers, read.cron_triggers) << label;
    EXPECT_EQ(built.climate_actions, read.climate_actions) << label;
    EXPECT_EQ(built.group_depth, read.group_depth) << label;
  }
  // The three built last hold one condition, three, and none.
  EXPECT_EQ(RuleCounts::of(configs[3]).conditions, 1u);
  EXPECT_EQ(RuleCounts::of(configs[4]).conditions, 3u);
  EXPECT_EQ(RuleCounts::of(configs[5]).conditions, 0u);
}

// --- Group depth (#472) ---

// `depth` groups, each the only member of the one above, the innermost holding `inner`.
static ConditionConfig chain(size_t depth, const ConditionConfig &inner) {
  ConditionConfig condition = inner;
  for (size_t i = 0; i < depth; i++) {
    ConditionConfig group;
    group.type = ConditionType::AND;
    group.sub_conditions.push_back(std::move(condition));
    condition = std::move(group);
  }
  return condition;
}

// The config's file, written and read back as the boot reads it.
static DeserializationError read_back(const AutomationConfig &config) {
  JsonDocument written;
  JsonObject obj = written.to<JsonObject>();
  config.serialize(obj);
  std::string text;
  serializeJson(written, text);
  JsonDocument read;
  return deserializeJson(read, text);
}

// A file reads condition groups back MAX_GROUP_DEPTH deep, as ArduinoJson's nesting limit has it;
// one deeper, empty or not, does not parse, and its count says so with a reason of its own. A
// condition that is no group adds no depth, whatever members a lambda left on it.
TEST(RuleDepth, AFileReadsGroupsBackToTheirDepth) {
  static_assert(MAX_GROUP_DEPTH == 4);
  AutomationConfig base;
  ASSERT_TRUE(load_rule(R"({"name":"Deep","triggers":[{"source":"startup"}],"condition":)" + std::string(LEAF) + "}",
                        base, nullptr));
  const ConditionConfig leaf = base.condition;
  ConditionConfig empty;
  empty.type = ConditionType::OR;
  ConditionConfig stray = leaf;
  stray.sub_conditions.push_back(chain(3, leaf));
  struct Case {
    ConditionConfig condition;
    size_t depth;
  };
  const std::vector<Case> cases = {
      {chain(MAX_GROUP_DEPTH, leaf), MAX_GROUP_DEPTH},
      {chain(MAX_GROUP_DEPTH, stray), MAX_GROUP_DEPTH},
      {chain(MAX_GROUP_DEPTH + 1, leaf), MAX_GROUP_DEPTH + 1},
      {chain(MAX_GROUP_DEPTH, empty), MAX_GROUP_DEPTH + 1},
  };
  for (const Case &c : cases) {
    AutomationConfig config = base;
    config.condition = c.condition;
    const RuleCounts counts = RuleCounts::of(config);
    EXPECT_EQ(counts.group_depth, c.depth);
    std::string why;
    if (c.depth <= MAX_GROUP_DEPTH) {
      EXPECT_EQ(read_back(config), DeserializationError::Ok) << c.depth;
      EXPECT_TRUE(counts.reads_back(&why));
      EXPECT_EQ(why, "");
    } else {
      EXPECT_EQ(read_back(config), DeserializationError::TooDeep) << c.depth;
      EXPECT_FALSE(counts.reads_back(&why));
      EXPECT_EQ(why, "Conditions nested more than 4 groups deep");
    }
  }
}

// The count of a built config goes one group past the depth and no further, so a chain of any
// length is counted on a stack of that depth.
TEST(RuleDepth, TheCountStopsPastTheDepth) {
  AutomationConfig config;
  ASSERT_TRUE(load_rule(R"({"name":"Deep","triggers":[{"source":"startup"}],"condition":)" + std::string(LEAF) + "}",
                        config, nullptr));
  config.condition = chain(20, config.condition);
  const RuleCounts counts = RuleCounts::of(config);
  EXPECT_EQ(counts.group_depth, MAX_GROUP_DEPTH + 1);
  EXPECT_EQ(counts.conditions, MAX_GROUP_DEPTH + 1);
  EXPECT_FALSE(counts.reads_back());
}

// --- Strings (#466) ---

// `json` with each "%s" replaced by `value`.
static std::string with(std::string json, const std::string &value) {
  for (size_t at = json.find("%s"); at != std::string::npos; at = json.find("%s", at + value.size()))
    json.replace(at, 2, value);
  return json;
}

// Each string key at its longest, with where it sits in a rule: a value one byte longer is refused
// with the reason, and the longest word an enum has still reads.
struct StringKey {
  const char *rule;  // "%s" stands for the quoted value
  const char *key;
  size_t longest;
  const char *at_longest;  // a value of that length the rule takes, "" for any of it
};

static const std::vector<StringKey> STRING_KEYS = {
    {R"({"name":"S","mode":%s,"triggers":[{"source":"startup"}]})", "mode", 8, "parallel"},
    {R"({"name":"S","triggers":[{"source":%s}]})", "source", 11, ""},
    {R"({"name":"S","triggers":[{"source":"input","type":%s,"object_id":"in_1"}]})", "type", 12, "state_change"},
    {R"({"name":"S","triggers":[{"source":"switch","type":%s,"object_id":"relay_1"}]})", "type", 12, "state_change"},
    {R"({"name":"S","triggers":[{"source":"temperature","type":%s,"object_id":"temp","threshold":1}]})", "type", 5,
     "below"},
    {R"({"name":"S","triggers":[{"source":"cron","cron":"* * * * * *","cron_preset":%s}]})", "cron_preset", 15,
     "every_n_minutes"},
    {R"({"name":"S","triggers":[{"source":"input","type":"press","object_id":%s}]})", "object_id", 127, ""},
    {R"({"name":"S","triggers":[{"source":"switch","type":"turn_on","object_id":%s}]})", "object_id", 127, ""},
    {R"({"name":"S","triggers":[{"source":"temperature","type":"below","object_id":%s,"threshold":1}]})", "object_id",
     127, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"condition":{"type":%s}})", "type", 11, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"condition":{"type":"input","object_id":%s}})", "object_id", 127,
     ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"condition":{"type":"switch","object_id":"relay_1","state":%s}})",
     "state", 5, "false"},
    {R"({"name":"S","triggers":[{"source":"startup"}],)"
     R"("condition":{"type":"temperature","object_id":%s,"temperature_type":"below","threshold":1}})",
     "object_id", 127, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],)"
     R"("condition":{"type":"temperature","object_id":"temp","temperature_type":%s,"threshold":1}})",
     "temperature_type", 5, "above"},
    // A member of a group in a group.
    {R"({"name":"S","triggers":[{"source":"startup"}],"condition":{"type":"and","conditions":[)"
     R"({"type":"or","conditions":[{"type":"input","object_id":%s}]}]}})",
     "object_id", 127, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"actions":[{"source":%s}]})", "source", 7, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":%s,"object_id":"relay_1"}]})",
     "type", 8, "turn_off"},
    {R"({"name":"S","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"toggle","object_id":%s}]})",
     "object_id", 127, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"else_actions":[{"source":"switch","type":"toggle","object_id":%s}]})",
     "object_id", 127, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"actions":[{"source":"climate","type":%s,"climate":"attic"}]})",
     "type", 10, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],"actions":[{"source":"climate","type":"turn_on","climate":%s}]})",
     "climate", 48, ""},
    {R"({"name":"S","triggers":[{"source":"startup"}],)"
     R"("actions":[{"source":"climate","type":"set_preset","climate":"attic","preset":%s}]})",
     "preset", 48, ""},
    // A follow's step.
    {R"({"name":"S","triggers":[{"source":"startup"}],"actions":[{"source":"climate","type":"follow","climate":"attic",)"
     R"("on":{"type":"set_preset","preset":%s},"off":{"type":"turn_off"}}]})",
     "preset", 48, ""},
    // The older format's one trigger.
    {R"({"name":"S","trigger":{"source":"input","type":"press","object_id":%s}})", "object_id", 127, ""},
};

static std::string quoted(const std::string &text) { return "\"" + text + "\""; }

// At its longest each key reads; one byte longer refuses the rule with the key and its longest.
TEST(RuleStrings, EachKeyTakesUpToItsLongest) {
  for (const StringKey &k : STRING_KEYS) {
    const std::string at = *k.at_longest != '\0' ? k.at_longest : std::string(k.longest, 'a');
    ASSERT_EQ(at.size(), k.longest) << k.rule;
    std::string error;
    AutomationConfig longest;
    // A word the enum has reads, and so does any text of an id or a key; any other text of an enum
    // word's length is a word it does not know, refused without a reason, as before.
    const std::string_view key = k.key;
    if (*k.at_longest != '\0' || key == "object_id" || key == "climate" || key == "preset")
      EXPECT_TRUE(load_rule(with(k.rule, quoted(at)), longest, &error)) << k.rule << " " << error;
    EXPECT_EQ(error, "") << k.rule;

    AutomationConfig past;
    EXPECT_FALSE(load_rule(with(k.rule, quoted(at + "a")), past, &error)) << k.rule;
    EXPECT_EQ(error, "\"" + std::string(k.key) + "\" is longer than " + std::to_string(k.longest) + " bytes") << k.rule;
  }
  // Read off the hub's and upstream's limits.
  static_assert(OBJECT_ID_MAX_BYTES == 127 && CLIMATE_ID_MAX_BYTES == 48);
}

// A value that is not a string is refused with the reason, rather than read as its JSON text.
TEST(RuleStrings, AValueThatIsNotAStringIsRefused) {
  for (const StringKey &k : STRING_KEYS) {
    for (const char *other : {"5", "true", R"(["a"])", R"({"a":"b"})"}) {
      AutomationConfig config;
      std::string error;
      EXPECT_FALSE(load_rule(with(k.rule, other), config, &error)) << k.rule << " " << other;
      EXPECT_EQ(error, "\"" + std::string(k.key) + "\" is not a string") << k.rule << " " << other;
    }
  }
  AutomationConfig cron;
  std::string error;
  EXPECT_FALSE(load_rule(R"({"name":"S","triggers":[{"source":"cron","cron":5}]})", cron, &error));
  EXPECT_EQ(error, "\"cron\" is not a string");
}

// An object id is hashed where the document holds it, as it was hashed from its copy; an absent one
// names no entity, as before.
TEST(RuleStrings, AnObjectIdHashesAsItDid) {
  AutomationConfig config;
  ASSERT_TRUE(load_rule(R"({"name":"S","triggers":[{"source":"input","type":"press","object_id":"in_1"}],)"
                        R"("actions":[{"source":"switch","type":"toggle"}]})",
                        config, nullptr));
  EXPECT_EQ(config.triggers[0].params.input.input_id, fnv1_hash(std::string("in_1")));
  EXPECT_EQ(config.actions[0].params.switch_action.switch_id, fnv1_hash(std::string("")));
}

}  // namespace esphome::automations::testing
