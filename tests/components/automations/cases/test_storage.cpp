#include "common.h"
#include <cstdint>
#include <map>
#include <set>
#include "esphome/components/switch_hold/switch_hold.h"
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace esphome::automations::testing {

static const char *const PRESS_RELAY_1 =
    R"({"id":1,"name":"Input press","enabled":true,"mode":"single","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
static const char *const ORPHAN =
    R"({"name":"Orphan","enabled":true,"mode":"single","triggers":[{"source":"input","type":"press","object_id":"no_such_input"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
static const char *const CRON_STEP =
    R"({"id":12,"name":"Cron Step","enabled":true,"mode":"single","triggers":[{"source":"cron","cron":"*/2 * * * * *","cron_preset":"custom"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})";

// What the loader must refuse whole, and the error it names for each.
static const std::vector<std::pair<const char *, const char *>> REFUSED = {
    {"badaction.json",
     R"({"name":"Bad Action","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"tugle","object_id":"relay_1"}]})"},
    {"bad_cond.json",
     R"({"name":"Bad Cond","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"temperature","object_id":"temp","threshold":25},"actions":[]})"},
    {"badcondtype.json",
     R"({"name":"Bad Cond Type","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"inupt","object_id":"in_2","state":"true"},"actions":[]})"},
    {"badcron.json",
     R"({"id":90,"name":"Bad Cron","triggers":[{"source":"cron","cron":"99 * * * * *","cron_preset":"custom"}],"actions":[]})"},
    {"badsource.json",
     R"({"name":"Bad Source","triggers":[{"source":"inupt","type":"press","object_id":"in_1"}],"actions":[]})"},
    {"badsub.json",
     R"({"name":"Bad Sub","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"and","conditions":[{"type":"input","object_id":"in_2"},{"type":"tempratur","object_id":"temp","temperature_type":"above","threshold":25}]},"actions":[]})"},
    {"badtype.json",
     R"({"name":"Bad Type","triggers":[{"source":"input","type":"pres","object_id":"in_1"}],"actions":[]})"},
    {"broken.json", R"({"id":91,"name":"Broken","enabled":true,"triggers":[{"sou)"},
    {"emptycond.json",
     R"({"name":"Empty Cond","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"and","conditions":[]},"actions":[]})"},
};

// A Cyrillic letter is two bytes, so a few dozen of them pass the 48 a file name holds.
static std::string repeat(const char *text, int count) {
  std::string out;
  for (int i = 0; i < count; i++)
    out += text;
  return out;
}

static std::string startup_rule(const std::string &name, uint32_t id = 0) {
  return R"({)" + (id == 0 ? std::string() : R"("id":)" + std::to_string(id) + ",") + R"("name":")" + name +
         R"(","triggers":[{"source":"startup"}]})";
}

class Storage : public ::testing::Test {
 protected:
  void SetUp() override {
    reset_entities();
    log().clear();
    mkdir(".storage", 0755);
    char folder[] = ".storage/XXXXXX";
    ASSERT_NE(mkdtemp(folder), nullptr);
    this->backend.path = folder;
    mkdir(this->rules().c_str(), 0755);
    this->engine = &this->new_engine();
  }

  void TearDown() override {
    for (FakeEngine *e : this->engines)
      e->forget();
    chmod(this->rules().c_str(), 0755);
    for (const std::string &name : this->files(true))
      remove((this->rules() + "/" + name).c_str());
    rmdir(this->rules().c_str());
    rmdir(this->backend.path.c_str());
  }

  // Engines outlive the test: the entities keep a callback into each one, and production never
  // destroys the component either. forget() empties them so later tests see nothing fire.
  FakeEngine &new_engine() {
    static std::vector<std::unique_ptr<FakeEngine>> all;
    all.push_back(std::make_unique<FakeEngine>());
    FakeEngine &e = *all.back();
    e.set_storage(&this->backend);
    e.with_clock();
    this->engines.push_back(&e);
    return e;
  }

  void boot() { this->engine->setup(); }
  // Boots and lets the startup event pass, as a device does before anything else reaches it.
  void start() {
    this->boot();
    this->engine->startup();
  }
  void reboot() {
    this->engine->forget();
    this->engine = &this->new_engine();
    this->engine->setup();
  }

  std::string rules() const { return this->backend.path + "/automations"; }
  void write(const std::string &file, const std::string &json) {
    std::ofstream out(this->rules() + "/" + file);
    out << json;
  }
  std::string read(const std::string &file) const {
    std::ifstream in(this->rules() + "/" + file);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
  }
  // The rule files, or with `all` everything in the folder.
  std::vector<std::string> files(bool all = false) const {
    std::vector<std::string> names;
    DIR *dir = opendir(this->rules().c_str());
    if (dir == nullptr)
      return names;
    while (struct dirent *entry = readdir(dir)) {
      std::string name = entry->d_name;
      if (name == "." || name == "..")
        continue;
      if (all || (name.size() > 5 && name.substr(name.size() - 5) == ".json"))
        names.push_back(name);
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
  }
  std::vector<std::string> names() const {
    std::vector<std::string> out;
    for (const auto &config : this->engine->configs().get_all_configs())
      out.push_back(config.name);
    return out;
  }
  const AutomationConfig *config(const std::string &name) const {
    for (const auto &config : this->engine->configs().get_all_configs()) {
      if (config.name == name)
        return &config;
    }
    return nullptr;
  }
  uint32_t id_of(const std::string &name) const {
    const AutomationConfig *c = this->config(name);
    return c == nullptr ? 0 : c->id;
  }
  bool built(const std::string &name) const {
    const auto &configs = this->engine->configs().get_all_configs();
    for (size_t i = 0; i < configs.size(); i++) {
      if (configs[i].name == name)
        return this->engine->rule(i) != nullptr;
    }
    return false;
  }
  AutomationConfig rule(const char *json) {
    AutomationConfig config;
    EXPECT_TRUE(load(json, config));
    return config;
  }
  void press(binary_sensor::BinarySensor &input) {
    this->engine->dispatch_binary_sensor_(&input, true);
    this->engine->dispatch_binary_sensor_(&input, false);
  }
  static LogCapture &log() { return LogCapture::instance(); }

  FakeStorage backend;
  FakeEngine *engine{nullptr};
  std::vector<FakeEngine *> engines;
  Entities &e = entities();
};

TEST_F(Storage, RefusesToRunWithoutAMountedStorage) {
  backend.mounted = false;
  boot();
  EXPECT_TRUE(engine->is_failed());
  EXPECT_TRUE(log().has(log().errors, "Storage not mounted"));
  EXPECT_EQ(engine->add_automation(rule(PRESS_RELAY_1)), 0u);
  EXPECT_TRUE(log().has(log().errors, "Automation storage is not available"));
}

TEST_F(Storage, LoadsTheFolderAndRepairsIt) {
  write("input_press.json", PRESS_RELAY_1);
  write(
      "click.json",
      R"({"id":2,"name":"Click","mode":"single","triggers":[{"source":"input","type":"click","object_id":"in_1"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})");
  write("zzz.json", CRON_STEP);
  write("tck.json", R"({"id":7,"name":"Tick","triggers":[{"source":"cron","cron":"* * * * * *"}],"actions":[]})");
  write(
      "longdelay.json",
      R"({"id":14,"name":"Long Delay","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_s":5000000}]})");
  write(
      "hugedelay.json",
      R"({"id":15,"name":"Huge Delay","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":5000000000}]})");
  write(
      "disabled.json",
      R"({"id":8,"name":"Disabled","enabled":false,"triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})");
  write("noid.json", R"({"name":"No Id","triggers":[{"source":"startup"}]})");
  write("orphan.json", ORPHAN);
  for (const auto &[name, json] : REFUSED)
    write(name, json);

  boot();
  EXPECT_FALSE(engine->is_failed());
  EXPECT_EQ(engine->configs().size(), 9u);

  // Every rule sits in the file its name maps to; the refused ones are exactly as written.
  std::vector<std::string> expected = {"click.json",      "cron_step.json",   "disabled.json",
                                       "huge_delay.json", "input_press.json", "long_delay.json",
                                       "no_id.json",      "orphan.json",      "tick.json"};
  for (const auto &[name, json] : REFUSED) {
    expected.push_back(name);
    EXPECT_EQ(read(name), json) << name;
  }
  std::sort(expected.begin(), expected.end());
  EXPECT_EQ(files(), expected);

  EXPECT_NE(read("cron_step.json").find(R"("cron":"*/2 * * * * *")"), std::string::npos);
  EXPECT_NE(read("cron_step.json").find(R"("cron_preset":"custom")"), std::string::npos);
  EXPECT_EQ(read("tick.json").find("cron_preset"), std::string::npos);
  EXPECT_NE(read("long_delay.json").find(R"("delay_ms":4294967294)"), std::string::npos);
  EXPECT_NE(read("huge_delay.json").find(R"("delay_ms":4294967294)"), std::string::npos);
  EXPECT_NE(read("no_id.json").find(R"("id":)"), std::string::npos);
  EXPECT_EQ(read("orphan.json"), ORPHAN);

  EXPECT_TRUE(config("Click")->enabled);
  EXPECT_FALSE(config("Disabled")->enabled);
  EXPECT_GT(id_of("No Id"), 15u);
  EXPECT_GT(id_of("Orphan"), 15u);
  EXPECT_NE(id_of("No Id"), id_of("Orphan"));
  EXPECT_TRUE(built("No Id"));
  EXPECT_FALSE(built("Orphan"));

  // The rules that did build run; the disabled one does not.
  press(e.in1);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(e.relay2.writes, 0);

  // Each refusal names the word and the file.
  EXPECT_TRUE(log().has(log().errors, "Unknown source 'inupt'"));
  EXPECT_TRUE(log().has(log().errors, "badsource.json"));
  EXPECT_TRUE(log().has(log().errors, "Unknown type 'pres'"));
  EXPECT_TRUE(log().has(log().errors, "Unknown type 'tugle'"));
  EXPECT_TRUE(log().has(log().errors, "Unknown type 'tempratur'"));
  EXPECT_TRUE(log().has(log().errors, "Missing temperature_type"));
  EXPECT_TRUE(log().has(log().errors, "Condition 'and' has no members"));
  EXPECT_TRUE(log().has(log().errors, "Invalid cron '99 * * * * *'"));
  EXPECT_TRUE(log().has(log().errors, "JSON parse error in"));
  EXPECT_TRUE(log().has(log().errors, "Automation 'Orphan': trigger cannot be built"));
  EXPECT_TRUE(log().has(log().warnings, "Not writing 'Orphan'"));
  EXPECT_TRUE(log().has(log().warnings, "leaving 'orphan.json' in place"));

  engine->dump_config();  // lists the rule that did not build without touching it
}

// serialize() would write a switch it cannot find as "": the file is the only record of which
// one the rule read, so it stays as written.
TEST_F(Storage, ARuleReadingASwitchThatIsNotThereKeepsItsFile) {
  static const char *const GATE =
      R"({"name":"Gate","triggers":[{"source":"startup"}],"condition":{"type":"switch","object_id":"no_such_relay","state":"false"},"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  write("gate.json", GATE);
  boot();
  ASSERT_NE(config("Gate"), nullptr);
  EXPECT_FALSE(built("Gate"));
  EXPECT_EQ(config("Gate")->build_error, "Condition: switch not found");
  EXPECT_EQ(read("gate.json"), GATE);
  EXPECT_TRUE(log().has(log().warnings, "Not writing 'Gate'"));
  // The build error names the switch as well: only a line the dump alone prints counts.
  log().clear();
  engine->dump_config();
  char line[64];
  std::snprintf(line, sizeof(line), "Condition: switch 0x%08X is false",
                static_cast<unsigned>(fnv1_hash("no_such_relay")));
  EXPECT_TRUE(log().has(log().lines, line));
}

// Through the switch's own callback: the state is already the new one when the rule reads it.
TEST_F(Storage, ASwitchConditionReadsTheStateItsOwnTriggerFiresOn) {
  boot();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Echo",
      "triggers":[{"source":"switch","type":"state_change","object_id":"relay_1"}],
      "condition":{"type":"switch","object_id":"relay_1"},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_2"}]})")),
            0u);
  e.relay1.turn_on();
  EXPECT_TRUE(e.relay2.state);
  e.relay1.turn_off();
  EXPECT_FALSE(e.relay2.state);
  EXPECT_EQ(e.relay2.writes, 2);
}

TEST_F(Storage, AnInterlockReadsTheOtherRelay) {
  boot();
  ASSERT_GT(
      engine->add_automation(rule(
          R"({"name":"Interlock","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"switch","object_id":"relay_1","state":"false"},"actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})")),
      0u);
  EXPECT_NE(read("interlock.json").find(R"({"type":"switch","object_id":"relay_1","state":"false"})"),
            std::string::npos);
  e.relay1.turn_on();
  press(e.in1);
  EXPECT_FALSE(e.relay2.state);
  e.relay1.turn_off();
  press(e.in1);
  EXPECT_TRUE(e.relay2.state);
}

TEST_F(Storage, DuplicatesGetFreshIdsAndNames) {
  write("a.json", R"({"id":5,"name":"Same","triggers":[{"source":"startup"}]})");
  write("b.json", R"({"id":5,"name":"Same","triggers":[{"source":"startup"}]})");
  boot();
  std::vector<std::string> got = names();
  std::sort(got.begin(), got.end());
  EXPECT_EQ(got, (std::vector<std::string>{"Same", "Same 2"}));
  EXPECT_EQ(id_of("Same") + id_of("Same 2"), 11u);
  EXPECT_EQ(files(), (std::vector<std::string>{"same.json", "same_2.json"}));
  EXPECT_TRUE(log().has(log().warnings, "Two automations named 'Same'"));
}

TEST_F(Storage, RulesSwappedBetweenFilesGoBackToTheirOwn) {
  write("a.json", R"({"id":1,"name":"B","triggers":[{"source":"startup"}]})");
  write("b.json", R"({"id":2,"name":"A","triggers":[{"source":"startup"}]})");
  boot();
  EXPECT_EQ(files(), (std::vector<std::string>{"a.json", "b.json"}));
  EXPECT_NE(read("a.json").find(R"("name":"A")"), std::string::npos);
  EXPECT_NE(read("b.json").find(R"("name":"B")"), std::string::npos);
  EXPECT_EQ(engine->configs().size(), 2u);
  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{"B", "A"}));  // id order: B is 1, A is 2
}

TEST_F(Storage, EmptyAndOversizedFilesAreLeftAlone) {
  write("empty.json", "");
  const std::string big = R"({"name":")" + std::string(17000, 'x') + R"(","triggers":[{"source":"startup"}]})";
  write("big.json", big);
  boot();
  EXPECT_EQ(engine->configs().size(), 0u);
  EXPECT_EQ(read("empty.json"), "");
  EXPECT_EQ(read("big.json"), big);
  EXPECT_TRUE(log().has(log().warnings, "Invalid file size"));
}

TEST_F(Storage, NamesCollideByTheFileTheyMapTo) {
  boot();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"My Rule","triggers":[{"source":"startup"}]})")), 0u);
  EXPECT_TRUE(engine->is_name_taken("my_rule"));
  EXPECT_TRUE(engine->is_name_taken("  MY-RULE "));
  EXPECT_FALSE(engine->is_name_taken("Other"));
  EXPECT_EQ(engine->add_automation(rule(R"({"name":"my rule","triggers":[{"source":"startup"}]})")), 0u);
  EXPECT_TRUE(log().has(log().errors, "Refusing to add 'my rule': that name is already in use"));
  EXPECT_EQ(files(), (std::vector<std::string>{"my_rule.json"}));
}

TEST_F(Storage, FilenamesAreSanitized) {
  boot();
  std::string thirty;
  for (int i = 0; i < 30; i++)
    thirty += "ф";  // two bytes each
  for (const char *name : {"  Hello,  World!! ", "Кухня свет", "!!!"})
    ASSERT_NE(engine->add_automation(
                  rule((R"({"name":")" + std::string(name) + R"(","triggers":[{"source":"startup"}]})").c_str())),
              0u);
  ASSERT_EQ(engine->add_automation(rule((R"({"name":")" + thirty + R"(","triggers":[{"source":"startup"}]})").c_str())),
            4u);
  std::string twenty_three;
  for (int i = 0; i < 23; i++)
    twenty_three += "ф";  // 46 bytes and the id's "-4": the 48, and no character cut in half
  // Four bytes each: a twelfth would pass the 46 left beside "-5".
  ASSERT_EQ(engine->add_automation(rule(startup_rule(repeat("🔥", 13)).c_str())), 5u);
  std::vector<std::string> expected = {"hello_world.json", "кухня_свет.json", "automation.json",
                                       twenty_three + "-4.json", repeat("🔥", 11) + "-5.json"};
  std::sort(expected.begin(), expected.end());
  EXPECT_EQ(files(), expected);
}

TEST_F(Storage, ANameIsAnyScriptButNoControlCharacter) {
  boot();
  uint32_t id = 0;
  for (const char *name : {"Кухня свет", "Küche Licht", "Żółć", "🔥 Boiler", "Ελλάδα"}) {
    id = engine->add_automation(rule(startup_rule(name).c_str()));
    EXPECT_NE(id, 0u) << name;
  }
  struct Case {
    std::string name;
    const char *error;
  };
  for (const Case &c :
       {Case{"Bell\a", "Name cannot contain control characters"},
        Case{"Tab\there", "Name cannot contain control characters"},
        Case{"Del\x7f", "Name cannot contain control characters"},
        Case{"Next\xc2\x85line", "Name cannot contain control characters"}, Case{"Cut \xd0", "Name is not valid UTF-8"},
        Case{"Bad \xff byte", "Name is not valid UTF-8"}, Case{"Overlong \xc0\xaf", "Name is not valid UTF-8"},
        Case{"Surrogate \xed\xa0\x80", "Name is not valid UTF-8"}}) {
    AutomationConfig config = rule(startup_rule("Placeholder").c_str());
    config.name = c.name;
    std::string error;
    EXPECT_EQ(engine->add_automation(config, &error), 0u) << c.error;
    EXPECT_EQ(error, c.error);
    error.clear();
    EXPECT_FALSE(engine->update_automation(id, config, &error)) << c.error;
    EXPECT_EQ(error, c.error);
  }
  EXPECT_EQ(names(), (std::vector<std::string>{"Кухня свет", "Küche Licht", "Żółć", "🔥 Boiler", "Ελλάδα"}));
}

// A file written before the rule was refused still loads, the panel showing the character as
// `?`, and the rule can be switched off without a rename.
TEST_F(Storage, AControlCharacterInAStoredNameStillLoads) {
  write("bell.json", R"({"id":1,"name":"Bell\u0007","triggers":[{"source":"startup"}]})");
  boot();
  EXPECT_EQ(names(), (std::vector<std::string>{"Bell\a"}));
  AutomationConfig off = *config("Bell\a");
  off.enabled = false;
  std::string error;
  EXPECT_TRUE(engine->update_automation(1, off, &error)) << error;
  EXPECT_FALSE(config("Bell\a")->enabled);
  off.name = "Bell\a\a";
  EXPECT_FALSE(engine->update_automation(1, off, &error));
  EXPECT_EQ(error, "Name cannot contain control characters");
}

// The two agree in their first 48 bytes, all a file name holds.
TEST_F(Storage, LongNamesThatStartAlikeAreTwoRules) {
  const std::string weekdays = "Свет на кухне по вечерам в будни";
  const std::string weekends = "Свет на кухне по вечерам в выходные";
  boot();
  ASSERT_EQ(engine->add_automation(rule(startup_rule(weekdays).c_str())), 1u);
  EXPECT_FALSE(engine->is_name_taken(weekends));
  ASSERT_EQ(engine->add_automation(rule(startup_rule(weekends).c_str())), 2u);
  const std::vector<std::string> expected = {"свет_на_кухне_по_вечерам-1.json", "свет_на_кухне_по_вечерам-2.json"};
  EXPECT_EQ(files(), expected);
  EXPECT_NE(read("свет_на_кухне_по_вечерам-2.json").find(weekends), std::string::npos);

  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{weekdays, weekends}));
  EXPECT_EQ(files(), expected);
}

// A name folds '-' to '_', so one spelling another rule's cut file name is a rule of its own.
TEST_F(Storage, ANameSpellingACutFileNameIsAnotherRule) {
  boot();
  ASSERT_EQ(engine->add_automation(rule(startup_rule(repeat("ф", 30)).c_str())), 1u);
  const std::string lookalike = repeat("ф", 23) + "-1";
  EXPECT_FALSE(engine->is_name_taken(lookalike));
  ASSERT_EQ(engine->add_automation(rule(startup_rule(lookalike).c_str())), 2u);
  const std::vector<std::string> expected = {repeat("ф", 23) + "-1.json", repeat("ф", 23) + "_1.json"};
  EXPECT_EQ(files(), expected);

  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{repeat("ф", 30), lookalike}));
  EXPECT_EQ(files(), expected);
}

// Before the id went into it, a long name's file was its first 48 bytes alone.
TEST_F(Storage, AFileCutTheOldWayMovesAtBoot) {
  write(repeat("ф", 24) + ".json", startup_rule(repeat("ф", 30), 4));
  boot();
  EXPECT_EQ(files(), (std::vector<std::string>{repeat("ф", 23) + "-4.json"}));
  EXPECT_NE(read(repeat("ф", 23) + "-4.json").find(R"("name":")" + repeat("ф", 30) + "\""), std::string::npos);

  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{repeat("ф", 30)}));
  EXPECT_EQ(files(), (std::vector<std::string>{repeat("ф", 23) + "-4.json"}));
}

// The old file name is the whole of a shorter name's: the long rule moves out before that one
// moves in.
TEST_F(Storage, AnOldCutFileGoesToTheNameItSpellsWhole) {
  write(repeat("ф", 24) + ".json", startup_rule(repeat("ф", 30), 4));
  write("x.json", startup_rule(repeat("ф", 24), 5));
  boot();
  EXPECT_EQ(files(), (std::vector<std::string>{repeat("ф", 23) + "-4.json", repeat("ф", 24) + ".json"}));
  EXPECT_NE(read(repeat("ф", 23) + "-4.json").find(R"("name":")" + repeat("ф", 30) + "\""), std::string::npos);
  EXPECT_NE(read(repeat("ф", 24) + ".json").find(R"("name":")" + repeat("ф", 24) + "\""), std::string::npos);
}

// A refused file holds the long rule's new name, so it stays in the old one, which the rule
// named after that file must then leave alone.
TEST_F(Storage, AnOldCutFileThatCannotMoveIsKept) {
  const std::string refused = "{";
  write(repeat("ф", 23) + "-4.json", refused);
  write(repeat("ф", 24) + ".json", startup_rule(repeat("ф", 30), 4));
  write("x.json", startup_rule(repeat("ф", 24), 5));
  boot();
  EXPECT_EQ(read(repeat("ф", 23) + "-4.json"), refused);
  EXPECT_NE(read(repeat("ф", 24) + ".json").find(R"("name":")" + repeat("ф", 30) + "\""), std::string::npos);
  EXPECT_NE(read("x.json").find(R"("name":")" + repeat("ф", 24) + "\""), std::string::npos);

  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{repeat("ф", 30), repeat("ф", 24)}));
}

// An orphan is never rewritten, so it stays in its old cut file; renamed to the name that file
// spells whole, it is already where it belongs.
TEST_F(Storage, AnOrphanInAnOldCutFileTakesTheNameItSpells) {
  std::string orphan = ORPHAN;
  orphan.replace(orphan.find("Orphan"), 6, repeat("ф", 30));
  write(repeat("ф", 24) + ".json", orphan);
  boot();
  ASSERT_EQ(files(), std::vector<std::string>{repeat("ф", 24) + ".json"});

  const uint32_t id = id_of(repeat("ф", 30));
  ASSERT_TRUE(engine->update_automation(id, rule(startup_rule(repeat("ф", 24)).c_str())));
  EXPECT_EQ(files(), std::vector<std::string>{repeat("ф", 24) + ".json"});
  EXPECT_NE(read(repeat("ф", 24) + ".json").find("startup"), std::string::npos);
}

TEST_F(Storage, ALongNameRenamedKeepsOneFile) {
  boot();
  const uint32_t id = engine->add_automation(rule(startup_rule(repeat("ф", 30)).c_str()));
  ASSERT_EQ(id, 1u);
  const std::string file = repeat("ф", 23) + "-1.json";

  // The same first 46 bytes: the same file.
  const std::string longer = repeat("ф", 23) + repeat("ж", 10);
  ASSERT_TRUE(engine->update_automation(id, rule(startup_rule(longer).c_str())));
  EXPECT_EQ(files(), std::vector<std::string>{file});
  EXPECT_NE(read(file).find(longer), std::string::npos);
  EXPECT_FALSE(engine->is_name_taken(repeat("ф", 30)));

  ASSERT_TRUE(engine->update_automation(id, rule(startup_rule("Short").c_str())));
  EXPECT_EQ(files(), std::vector<std::string>{"short.json"});
  ASSERT_TRUE(engine->update_automation(id, rule(startup_rule(repeat("ж", 30)).c_str())));
  EXPECT_EQ(files(), std::vector<std::string>{repeat("ж", 23) + "-1.json"});
}

TEST_F(Storage, ASecondLongNameKeepsItWholeAndTakesANumber) {
  const std::string name = repeat("ф", 30);
  write("a.json", startup_rule(name, 1));
  write("b.json", startup_rule(name, 2));
  boot();
  std::vector<std::string> got = names();
  std::sort(got.begin(), got.end());
  EXPECT_EQ(got, (std::vector<std::string>{name, name + " 2"}));
  EXPECT_EQ(files(), (std::vector<std::string>{repeat("ф", 23) + "-1.json", repeat("ф", 23) + "-2.json"}));
  ASSERT_NE(config(name + " 2"), nullptr);
  EXPECT_EQ(config(name + " 2")->file, repeat("ф", 23) + "-" + std::to_string(id_of(name + " 2")) + ".json");
  EXPECT_TRUE(log().has(log().warnings, "Two automations named"));
}

// The number a duplicate takes stays within the limit: the name gives up its end for it, and the
// renamed rule saves again as it is. A name from before the limit is cut the same way. A name that
// is not UTF-8, which only a file written by hand or a firmware before the check holds, keeps
// every byte: a cut would end it at its first bad one and write that to its file.
TEST_F(Storage, ADuplicateGivesUpTheEndOfItsNameForTheNumber) {
  const std::string full = repeat("ж", 48);
  const std::string legacy = repeat("ф", 60);
  const std::string latin1 = "Caf\xE9 hall";
  write("a.json", startup_rule(full, 1));
  write("b.json", startup_rule(full, 2));
  write("c.json", startup_rule(legacy, 3));
  write("d.json", startup_rule(legacy, 4));
  write("e.json", startup_rule(latin1, 5));
  write("f.json", startup_rule(latin1, 6));
  boot();
  ASSERT_EQ(engine->configs().size(), 6u);
  // The legacy name is cut to 48 at boot first, then told apart as the full one is.
  for (const std::string &name :
       {full, repeat("ж", 46) + " 2", repeat("ф", 48), repeat("ф", 46) + " 2", latin1, latin1 + " 2"})
    EXPECT_NE(config(name), nullptr) << name;
  // Nor is a name cut at the bad byte written to any file.
  for (const std::string &file : files())
    EXPECT_EQ(read(file).find(R"("Caf 2")"), std::string::npos) << file;
  const std::string renamed = repeat("ж", 46) + " 2";
  std::string error;
  EXPECT_TRUE(engine->update_automation(id_of(renamed), rule(startup_rule(renamed).c_str()), &error)) << error;
}

TEST_F(Storage, CaseFoldsInALongNameToo) {
  boot();
  ASSERT_NE(engine->add_automation(rule(startup_rule("Pump").c_str())), 0u);
  EXPECT_TRUE(engine->is_name_taken("pump"));
  EXPECT_EQ(engine->add_automation(rule(startup_rule("pump").c_str())), 0u);

  // 40 characters, 75 bytes: within the name limit, past the 48 bytes a file name holds.
  ASSERT_EQ(engine->add_automation(rule(startup_rule("Откачать подвал каждый вечер после дождя").c_str())), 2u);
  EXPECT_TRUE(engine->is_name_taken("ОТКАЧАТЬ ПОДВАЛ КАЖДЫЙ ВЕЧЕР ПОСЛЕ ДОЖДЯ"));
  // Past the cut, the rest of the name still tells two apart.
  EXPECT_FALSE(engine->is_name_taken("Откачать подвал каждый вечер после ливня"));
  EXPECT_EQ(files(), (std::vector<std::string>{"pump.json", "откачать_подвал_каждый_в-2.json"}));
}

// A name is at most 48 characters, counted as characters, as thermostats and schedules count
// theirs: 48 Cyrillic letters are 96 bytes and pass, as do 48 of four bytes each.
TEST_F(Storage, ANameIsAtMost48Characters) {
  boot();
  std::string cyrillic;
  std::string four_bytes;
  for (int i = 0; i < 48; i++) {
    cyrillic += "ж";
    four_bytes += "\U0001F600";
  }
  for (const std::string &name : {std::string(48, 'a'), cyrillic, four_bytes}) {
    std::string error;
    EXPECT_NE(engine->add_automation(rule(startup_rule(name.c_str()).c_str()), &error), 0u) << error;
  }
  for (const std::string &name : {std::string(49, 'b'), cyrillic + "ы", four_bytes + "b"}) {
    std::string error;
    EXPECT_EQ(engine->add_automation(rule(startup_rule(name.c_str()).c_str()), &error), 0u) << name;
    EXPECT_EQ(error, "Name is longer than 48 characters") << name;
  }
  EXPECT_EQ(engine->configs().size(), 3u);
}

// The early check on a body counts as far as it can without a copy: a name past four bytes a
// character is too long whatever it holds, and one that is not UTF-8 counts up to where it breaks.
TEST(Names, FitsCountsWhatItCanOfAnyName) {
  std::string error;
  EXPECT_TRUE(AutomationStorage::name_fits(repeat("\U0001F600", 48)));
  EXPECT_FALSE(AutomationStorage::name_fits(repeat("\U0001F600", 48) + "a", &error));
  EXPECT_EQ(error, "Name is longer than 48 characters");
  EXPECT_TRUE(AutomationStorage::name_fits("Bad \xff byte")) << "check_name() refuses it";
  EXPECT_FALSE(AutomationStorage::name_fits(std::string(49, 'a') + "\xff")) << "counted up to the break";
  error.clear();
  EXPECT_FALSE(AutomationStorage::name_fits("\xff" + std::string(192, 'a'), &error));
  EXPECT_EQ(error, "Name is longer than 48 characters");
}

// A name an older firmware took past the limit is cut to it at boot, as a save counts it: the rule
// loads and runs under the cut name, its file is written to match and moved to the name's own, the
// cut is logged, and a save of it, switching it off, goes through as for any other (#440).
TEST_F(Storage, ALongNameFromBeforeTheLimitIsCutAtBoot) {
  const std::string long_name(60, 'p');
  const std::string cut(NAME_MAX_LENGTH, 'p');
  write(
      "old.json",
      R"({"id":1,"name":")" + long_name +
          R"(","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})");
  boot();
  EXPECT_EQ(names(), std::vector<std::string>{cut});
  ASSERT_TRUE(built(cut));
  press(e.in1);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(files(), std::vector<std::string>{cut + ".json"});
  EXPECT_NE(read(cut + ".json").find(R"("name":")" + cut + "\""), std::string::npos);
  EXPECT_TRUE(
      log().has(log().warnings, ("Automation '" + long_name + "': name cut to 48 characters, '" + cut + "'").c_str()));

  AutomationConfig off = *config(cut);
  off.enabled = false;
  std::string error;
  EXPECT_TRUE(engine->update_automation(1, std::move(off), &error)) << error;
  EXPECT_FALSE(config(cut)->enabled);

  // Cut once: the next boot finds the name within the limit.
  const size_t logged = log().count(log().warnings, "name cut to");
  reboot();
  EXPECT_EQ(names(), std::vector<std::string>{cut});
  EXPECT_EQ(log().count(log().warnings, "name cut to"), logged);
}

// A rule already in the file its cut name maps to stays there, and the file is written all the same:
// the next boot finds the cut name in it, and cuts nothing.
TEST_F(Storage, ACutNameIsWrittenToTheFileItAlreadyHas) {
  const std::string cut(NAME_MAX_LENGTH, 'q');
  write(cut + ".json", startup_rule(std::string(60, 'q'), 1));
  boot();
  EXPECT_EQ(files(), std::vector<std::string>{cut + ".json"});
  EXPECT_NE(read(cut + ".json").find(R"("name":")" + cut + "\""), std::string::npos);
  const size_t logged = log().count(log().warnings, "name cut to");
  reboot();
  EXPECT_EQ(names(), std::vector<std::string>{cut});
  EXPECT_EQ(log().count(log().warnings, "name cut to"), logged);
}

// Counted in characters, as a save counts: 60 Cyrillic letters keep 48, the file named after the
// cut as for any name past the 48 bytes a file name holds.
TEST_F(Storage, ALongNameIsCutInCharacters) {
  write("old.json", startup_rule(repeat("ж", 60), 3));
  boot();
  EXPECT_EQ(names(), std::vector<std::string>{repeat("ж", 48)});
  EXPECT_EQ(files(), std::vector<std::string>{repeat("ж", 23) + "-3.json"});
}

// A cut that meets another rule's name is told apart as any two names alike are at boot: one of
// them takes a number, its name giving up its end for it.
TEST_F(Storage, ACutNameThatMeetsAnotherIsToldApart) {
  write("a.json", startup_rule(std::string(48, 'x') + "yyy", 1));
  write("b.json", startup_rule(std::string(48, 'x'), 2));
  boot();
  std::vector<std::string> got = names();
  std::sort(got.begin(), got.end());
  EXPECT_EQ(got, (std::vector<std::string>{std::string(46, 'x') + " 2", std::string(48, 'x')}));
  EXPECT_TRUE(log().has(log().warnings, "Two automations named"));
  for (const std::string &name : got)
    EXPECT_TRUE(AutomationStorage::name_fits(name)) << name;
}

// A name that is not UTF-8 within its first 48 characters is cut at 192 bytes, and a duplicate of
// it gives up bytes for its number within them too, as one already at 192 bytes does: a boot that
// finds the names this one leaves cuts nothing and renames nothing.
TEST_F(Storage, ANameThatIsNotUtf8IsCutAndToldApartWithinItsBytes) {
  const std::string cut = "\xff" + std::string(191, 'c');
  const std::string full = "\xfe" + std::string(191, 'e');
  // 48 characters in 190 bytes, then two bad ones: the bytes given up for the number take the bad
  // ones with them, and what is left is counted in characters as any name is.
  const std::string clean_cut = repeat("\U0001F600", 46) + "€€" + "\xff\xff";
  write("a.json", startup_rule("\xff" + std::string(200, 'c'), 1));
  write("b.json", startup_rule("\xff" + std::string(200, 'c'), 2));
  write("c.json", startup_rule(full, 3));
  write("d.json", startup_rule(full, 4));
  write("e.json", startup_rule(clean_cut, 5));
  write("f.json", startup_rule(clean_cut, 6));
  boot();
  std::vector<std::string> got = names();
  std::sort(got.begin(), got.end());
  std::vector<std::string> want = {cut,       cut.substr(0, 190) + " 2",      full, full.substr(0, 190) + " 2",
                                   clean_cut, repeat("\U0001F600", 46) + " 2"};
  std::sort(want.begin(), want.end());
  EXPECT_EQ(got, want);
  for (const std::string &name : got)
    EXPECT_TRUE(AutomationStorage::name_fits(name)) << name.size();
  EXPECT_EQ(log().count(log().warnings, "name cut to"), 2u);

  // Their files hold them from here on; written here under names of their own, as a filesystem
  // that refuses a file name past UTF-8 would not take the ones they map to.
  for (const std::string &file : files(true))
    std::remove((rules() + "/" + file).c_str());
  for (size_t i = 0; i < want.size(); i++)
    write("r" + std::to_string(i) + ".json", startup_rule(want[i], static_cast<uint32_t>(i + 1)));
  const size_t cuts = log().count(log().warnings, "name cut to");
  const size_t renames = log().count(log().warnings, "Two automations named");
  reboot();
  got = names();
  std::sort(got.begin(), got.end());
  EXPECT_EQ(got, want);
  EXPECT_EQ(log().count(log().warnings, "name cut to"), cuts);
  EXPECT_EQ(log().count(log().warnings, "Two automations named"), renames);
}

// A cut whose file cannot be written leaves the rule running under the cut name and its file as it
// was, with the long name: the next boot cuts it again, and writes it once it can.
TEST_F(Storage, ACutThatCannotBeWrittenRunsAndIsCutAgain) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  const std::string long_name(60, 'w');
  const std::string cut(NAME_MAX_LENGTH, 'w');
  const std::string old =
      R"({"id":1,"name":")" + long_name +
      R"(","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  write("old.json", old);
  chmod(rules().c_str(), 0500);
  boot();
  chmod(rules().c_str(), 0755);
  EXPECT_EQ(names(), std::vector<std::string>{cut});
  ASSERT_TRUE(built(cut));
  press(e.in1);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(files(), std::vector<std::string>{"old.json"});
  EXPECT_EQ(read("old.json"), old);
  EXPECT_TRUE(log().has(log().warnings, "Could not write"));

  const size_t cuts = log().count(log().warnings, "name cut to");
  reboot();
  EXPECT_EQ(names(), std::vector<std::string>{cut});
  EXPECT_EQ(log().count(log().warnings, "name cut to"), cuts + 1);
  EXPECT_EQ(files(), std::vector<std::string>{cut + ".json"});
}

// A rule naming an entity that is not there is never rewritten: its name is cut where it runs, and
// its file keeps the long one until the entity is back (#440).
TEST_F(Storage, AnOrphanWithALongNameKeepsItsFile) {
  std::string orphan = ORPHAN;
  orphan.replace(orphan.find("Orphan"), 6, std::string(60, 'o'));
  write("orphan.json", orphan);
  boot();
  EXPECT_EQ(names(), std::vector<std::string>{std::string(48, 'o')});
  EXPECT_EQ(read("orphan.json"), orphan);
}

// What a save takes, the cut takes: whole characters to 48, before any byte that is not UTF-8, and
// a name that is not UTF-8 within its first 48 characters at 192 bytes. A name that fits stays.
TEST(Names, FitNameCutsToWhatASaveTakes) {
  struct Case {
    std::string name;
    std::string fitted;
  };
  const std::vector<Case> cases = {
      {std::string(60, 'a'), std::string(48, 'a')},
      {repeat("ж", 49), repeat("ж", 48)},
      {repeat("\U0001F600", 49), repeat("\U0001F600", 48)},
      {std::string(60, 'b') + "\xff", std::string(48, 'b')},
      {"\xff" + std::string(200, 'c'), "\xff" + std::string(191, 'c')},
      {std::string(48, 'd'), std::string(48, 'd')},
      {"Caf\xE9 hall", "Caf\xE9 hall"},
      {"Bell\a", "Bell\a"},
  };
  for (const Case &c : cases) {
    EXPECT_EQ(AutomationStorage::fit_name(c.name), c.fitted) << c.name.substr(0, 20);
    EXPECT_TRUE(AutomationStorage::name_fits(AutomationStorage::fit_name(c.name))) << c.name.substr(0, 20);
  }
}

// Latin, Greek and Cyrillic alike, and the file is named in the folded case.
TEST_F(Storage, CaseFoldsInEveryScript) {
  boot();
  for (const char *name : {"Кухня свет", "Café", "Οδός"})
    ASSERT_NE(engine->add_automation(rule(startup_rule(name).c_str())), 0u) << name;
  for (const char *name : {"КУХНЯ СВЕТ", "кухня-свет", "CAFÉ", "café", "ΟΔΌΣ", "οδός"}) {
    EXPECT_TRUE(engine->is_name_taken(name)) << name;
    std::string error;
    EXPECT_EQ(engine->add_automation(rule(startup_rule(name).c_str()), &error), 0u) << name;
  }
  // Outside those scripts a letter is compared as it is.
  EXPECT_FALSE(engine->is_name_taken("Ⴀ"));
  ASSERT_NE(engine->add_automation(rule(startup_rule("Ⴀ").c_str())), 0u);
  EXPECT_FALSE(engine->is_name_taken("ⴀ"));
  EXPECT_FALSE(engine->is_name_taken("Οδος")) << "a letter with an accent is another letter";
  EXPECT_EQ(files(), (std::vector<std::string>{"café.json", "οδόσ.json", "кухня_свет.json", "Ⴀ.json"}));
  EXPECT_TRUE(engine->update_automation(1, rule(startup_rule("КУХНЯ СВЕТ").c_str()))) << "its own name is no clash";
  EXPECT_EQ(names(), (std::vector<std::string>{"КУХНЯ СВЕТ", "Café", "Οδός", "Ⴀ"}));
}

// A file an older firmware named after the name as written moves to the folded one, and two
// rules whose names are one in the folded case are told apart.
TEST_F(Storage, NamesAlikeButForCaseAreToldApartAtBoot) {
  write("Свет.json", R"({"id":1,"name":"Свет","triggers":[{"source":"startup"}]})");
  write("СВЕТ.json", R"({"id":2,"name":"СВЕТ","triggers":[{"source":"startup"}]})");
  write("Кухня_свет.json", R"({"id":3,"name":"Кухня свет","triggers":[{"source":"startup"}]})");
  boot();
  std::vector<std::string> got = names();
  std::sort(got.begin(), got.end());
  // Which of the two keeps its name is the order the folder lists them in.
  EXPECT_TRUE(got == (std::vector<std::string>{"Кухня свет", "СВЕТ", "Свет 2"}) ||
              got == (std::vector<std::string>{"Кухня свет", "СВЕТ 2", "Свет"}))
      << got[1] << ", " << got[2];
  EXPECT_EQ(files(), (std::vector<std::string>{"кухня_свет.json", "свет.json", "свет_2.json"}));
  EXPECT_TRUE(log().has(log().warnings, "Two automations named"));

  reboot();
  std::vector<std::string> again = names();
  std::sort(again.begin(), again.end());
  EXPECT_EQ(again, got);
  EXPECT_EQ(files(), (std::vector<std::string>{"кухня_свет.json", "свет.json", "свет_2.json"}));
}

TEST_F(Storage, RulesRunThroughTheEntityCallback) {
  write("input_press.json", PRESS_RELAY_1);
  boot();
  e.in1.publish_state(true);
  EXPECT_TRUE(e.relay1.state);
}

TEST_F(Storage, AnAnnouncedLevelIsNotAPress) {
  write("input_press.json", PRESS_RELAY_1);
  write(
      "click.json",
      R"({"id":2,"name":"Click","triggers":[{"source":"input","type":"click","object_id":"in_1"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})");
  boot();

  // An inversion flip re-emits the input's state: no press, and no click half-way through.
  engine->expect_level(&e.in1);
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay1.writes, 0);
  engine->ms = 100;
  e.in1.publish_state(false);
  EXPECT_EQ(e.relay2.writes, 0);

  // The mark is spent: the next real edge is a press again.
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay1.writes, 1);

  // An input no rule subscribed to takes no mark.
  engine->expect_level(&e.in2);
  EXPECT_TRUE(
      engine->add_automation(rule(
          R"({"name":"In 2","triggers":[{"source":"input","type":"press","object_id":"in_2"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})")) !=
      0u);
  e.in2.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 1);
}

TEST_F(Storage, NamesTheRulesThatNameAnInputBuiltOrNot) {
  write("input_press.json", PRESS_RELAY_1);
  write("gated.json",
        R"({"id":2,"name":"Gated","triggers":[{"source":"startup"}],"condition":{"type":"and","conditions":[)"
        R"({"type":"input","object_id":"in_2","state":"true"},{"type":"or","conditions":[)"
        R"({"type":"input","object_id":"in_1","state":"false"}]}]},"actions":[]})");
  // Not built: it names an input this firmware lacks, and in_1 too.
  write("orphan.json",
        R"({"id":3,"name":"Orphan","triggers":[{"source":"input","type":"press","object_id":"no_such_input"},)"
        R"({"source":"input","type":"release","object_id":"in_1"}],"actions":[]})");
  // A sensor's hash in a temperature trigger is no input.
  write(
      "warm.json",
      R"({"id":4,"name":"Warm","triggers":[{"source":"temperature","type":"above","object_id":"in_1","threshold":25}],)"
      R"("actions":[]})");
  boot();
  ASSERT_FALSE(built("Orphan"));
  EXPECT_EQ(engine->rules_naming_binary_sensor(fnv1_hash("in_1")),
            (std::vector<std::string>{"Input press", "Gated", "Orphan"}));
  EXPECT_EQ(engine->rules_naming_binary_sensor(fnv1_hash("in_2")), (std::vector<std::string>{"Gated"}));
  EXPECT_EQ(engine->rules_naming_binary_sensor(fnv1_hash("no_such_input")), (std::vector<std::string>{"Orphan"}));
  EXPECT_TRUE(engine->rules_naming_binary_sensor(fnv1_hash("relay_1")).empty());
}

TEST_F(Storage, TheApiEditsRulesAndTheirFiles) {
  boot();
  const uint32_t id = engine->add_automation(rule(
      R"({"name":"Dynamic","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})"));
  ASSERT_NE(id, 0u);
  EXPECT_EQ(files(), (std::vector<std::string>{"dynamic.json"}));
  press(e.in1);
  EXPECT_EQ(e.relay1.writes, 1);

  // A rule that cannot be built is neither kept nor written.
  AutomationConfig bad = rule(R"({"name":"Bad Cond","triggers":[{"source":"startup"}]})");
  bad.condition.type = ConditionType::TEMPERATURE;
  bad.condition.sensor_id = fnv1_hash("temp");
  EXPECT_EQ(engine->add_automation(bad), 0u);
  EXPECT_EQ(engine->configs().size(), 1u);
  EXPECT_EQ(files(), (std::vector<std::string>{"dynamic.json"}));
  EXPECT_TRUE(log().has(log().errors, "Failed to create automation 'Bad Cond'"));

  EXPECT_TRUE(engine->update_automation(
      id,
      rule(
          R"({"name":"Dynamic","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})")));
  press(e.in1);
  EXPECT_EQ(e.relay1.writes, 1);
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_NE(read("dynamic.json").find("relay_2"), std::string::npos);

  // A rename moves the file; a name in use is refused.
  EXPECT_TRUE(engine->update_automation(id, rule(R"({"name":"Renamed","triggers":[{"source":"startup"}]})")));
  EXPECT_EQ(files(), (std::vector<std::string>{"renamed.json"}));
  EXPECT_EQ(id_of("Renamed"), id);
  const uint32_t second = engine->add_automation(rule(R"({"name":"Second","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(second, 0u);
  EXPECT_NE(second, id);
  EXPECT_FALSE(engine->update_automation(second, rule(R"({"name":"renamed","triggers":[{"source":"startup"}]})")));
  EXPECT_TRUE(log().has(log().errors, "Refusing to rename automation"));
  EXPECT_FALSE(engine->update_automation(99, rule(R"({"name":"Nobody","triggers":[{"source":"startup"}]})")));
  bool persisted = true;
  EXPECT_FALSE(engine->remove_automation(99, &persisted));
  EXPECT_FALSE(persisted);

  EXPECT_TRUE(engine->remove_automation(id, &persisted));
  EXPECT_TRUE(persisted);
  EXPECT_EQ(files(), (std::vector<std::string>{"second.json"}));
  EXPECT_EQ(engine->configs().size(), 1u);
}

TEST_F(Storage, DisablingIsPersistedUnlessTheRuleIsAnOrphan) {
  write(
      "delayed.json",
      R"({"id":10,"name":"Delayed","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"},{"source":"delay","delay_ms":900},{"source":"switch","type":"turn_on","object_id":"relay_2"}]})");
  write("orphan.json", ORPHAN);
  boot();

  press(e.in1);
  EXPECT_TRUE(e.relay1.state);
  ASSERT_EQ(engine->delays.size(), 1u);
  bool persisted = false;
  EXPECT_TRUE(engine->set_enable_automation(10, false, &persisted));
  EXPECT_TRUE(persisted);
  EXPECT_TRUE(engine->delays.empty());  // the pending step went with the rule
  EXPECT_NE(read("delayed.json").find(R"("enabled":false)"), std::string::npos);

  // The orphan takes the change but its file is the only record of the input it names.
  persisted = true;
  EXPECT_TRUE(engine->set_enable_automation(id_of("Orphan"), false, &persisted));
  EXPECT_FALSE(persisted);
  EXPECT_EQ(read("orphan.json"), ORPHAN);
  EXPECT_TRUE(log().has(log().warnings, "disabled, but the change was not saved"));
  EXPECT_FALSE(engine->set_enable_automation(99, false, &persisted));

  reboot();
  EXPECT_FALSE(config("Delayed")->enabled);
  EXPECT_TRUE(config("Orphan")->enabled);
  reset_entities();
  press(e.in1);
  EXPECT_EQ(e.relay1.writes, 0);
}

TEST_F(Storage, ASecondBootReadsBackTheFolder) {
  write("input_press.json", PRESS_RELAY_1);
  write("zzz.json", CRON_STEP);
  write("orphan.json", ORPHAN);
  boot();
  EXPECT_EQ(id_of("Orphan"), 13u);
  EXPECT_EQ(engine->add_automation(rule(R"({"name":"Dynamic","triggers":[{"source":"startup"}]})")), 14u);

  reboot();
  // In id order; the orphan is restamped on every boot because its file is never rewritten.
  EXPECT_EQ(names(), (std::vector<std::string>{"Input press", "Cron Step", "Dynamic", "Orphan"}));
  EXPECT_EQ(id_of("Orphan"), 15u);
  EXPECT_EQ(read("orphan.json"), ORPHAN);

  engine->reset_all();
  EXPECT_EQ(engine->configs().size(), 0u);
  EXPECT_TRUE(files().empty());
}

TEST_F(Storage, ARefusedFileIsNeverWrittenOver) {
  const char *refused =
      R"({"name":"Porch","triggers":[{"source":"input","type":"pres","object_id":"in_1"}],"actions":[]})";
  write("porch.json", refused);
  write("x.json", R"({"id":1,"name":"Porch","triggers":[{"source":"startup"}]})");
  boot();
  EXPECT_EQ(engine->configs().size(), 1u);
  EXPECT_EQ(read("porch.json"), refused);
  EXPECT_NE(read("x.json").find(R"("name":"Porch")"), std::string::npos);
  EXPECT_TRUE(log().has(log().warnings, "Not writing 'porch.json': a file the loader refused is there"));

  // The API is held to the same rule, for a new name and for a rename.
  EXPECT_TRUE(engine->remove_automation(1));
  EXPECT_EQ(engine->add_automation(rule(R"({"name":"porch","triggers":[{"source":"startup"}]})")), 0u);
  EXPECT_TRUE(log().has(log().errors, "Refusing to add 'porch': a file the loader refused has that name"));
  const uint32_t other = engine->add_automation(rule(R"({"name":"Other","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(other, 0u);
  EXPECT_FALSE(engine->update_automation(other, rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})")));
  EXPECT_EQ(read("porch.json"), refused);
  EXPECT_EQ(files(), (std::vector<std::string>{"other.json", "porch.json"}));
}

// A file the flash will not unlink is blanked instead, or the rule it holds is read back at
// the next boot: beside its own rename as a duplicate, or after a removal that reported done.
TEST_F(Storage, AFileThatWillNotDeleteIsBlanked) {
  boot();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  engine->undeletable.push_back("porch.json");

  bool persisted = false;
  ASSERT_TRUE(
      engine->update_automation(id, rule(R"({"name":"Gate","triggers":[{"source":"startup"}]})"), nullptr, &persisted));
  EXPECT_TRUE(persisted);
  EXPECT_EQ(files(), (std::vector<std::string>{"gate.json", "porch.json"}));
  EXPECT_EQ(read("porch.json"), "");
  EXPECT_TRUE(log().has(log().warnings, "Failed to delete file"));

  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{"Gate"}));
}

// A rename whose old file can be neither removed nor blanked is done, and says it does not last:
// the next boot loads the old file too, the rule back under its old name.
TEST_F(Storage, ARenameThatCannotDropTheOldFileSaysSo) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  boot();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  engine->undeletable.push_back("porch.json");
  chmod((rules() + "/porch.json").c_str(), 0444);
  bool persisted = true;
  EXPECT_TRUE(
      engine->update_automation(id, rule(R"({"name":"Gate","triggers":[{"source":"startup"}]})"), nullptr, &persisted));
  EXPECT_FALSE(persisted);
  EXPECT_EQ(names(), std::vector<std::string>{"Gate"});
  chmod((rules() + "/porch.json").c_str(), 0644);
  engine->undeletable.clear();
  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{"Gate", "Porch"}));
}

// The file API reaches the same partition, so a rule's file can be gone before the engine drops
// the rule. There is nothing to blank then, and putting an empty file back would take the name
// away from every rule after it.
TEST_F(Storage, ARuleWhoseFileIsAlreadyGoneLeavesNoneBehind) {
  boot();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  ASSERT_EQ(remove((rules() + "/porch.json").c_str()), 0);

  bool persisted = false;
  EXPECT_TRUE(engine->remove_automation(id, &persisted));
  EXPECT_TRUE(persisted);
  EXPECT_TRUE(files(true).empty());
  EXPECT_NE(engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})")), 0u);
}

TEST_F(Storage, ARuleWhoseFileWillNotDeleteStaysRemoved) {
  boot();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  engine->undeletable.push_back("porch.json");

  bool persisted = false;
  EXPECT_TRUE(engine->remove_automation(id, &persisted));
  EXPECT_TRUE(persisted);
  EXPECT_EQ(read("porch.json"), "");
  reboot();
  EXPECT_TRUE(names().empty());
}

// A file whose state cannot be read is not taken for gone: a folder that cannot be searched answers
// a stat with EACCES, not ENOENT, and the removal that cannot reach the file says it does not last.
TEST_F(Storage, AFileThatCannotBeLookedAtIsNotTakenForGone) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root reads anywhere";
  boot();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  chmod(rules().c_str(), 0600);
  bool persisted = true;
  EXPECT_TRUE(engine->remove_automation(id, &persisted));
  chmod(rules().c_str(), 0755);
  EXPECT_FALSE(persisted);
  reboot();
  EXPECT_EQ(names(), std::vector<std::string>{"Porch"});
}

// The file API can delete the folder while the device runs; a save makes it again, as the
// schedules' and the thermostats' do, rather than refuse every rule until a restart.
TEST_F(Storage, AFolderDeletedWhileRunningIsMadeAgainBySave) {
  boot();
  ASSERT_EQ(rmdir(rules().c_str()), 0);
  std::string error;
  EXPECT_NE(engine->add_automation(rule(PRESS_RELAY_1), &error), 0u) << error;
  EXPECT_EQ(files(), std::vector<std::string>{"input_press.json"});
}

TEST_F(Storage, ResetLeavesNothingToLoadBack) {
  boot();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})")), 0u);
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Gate","triggers":[{"source":"startup"}]})")), 0u);
  engine->undeletable.push_back("porch.json");

  engine->reset_all();
  EXPECT_EQ(files(), (std::vector<std::string>{"porch.json"}));
  EXPECT_EQ(read("porch.json"), "");
  reboot();
  EXPECT_TRUE(names().empty());
}

// The boot-time rename goes through the same call, so a stale name cannot come back either.
TEST_F(Storage, AStaleNameThatWillNotDeleteIsBlankedAtBoot) {
  write("old_name.json", R"({"id":1,"name":"New Name","triggers":[{"source":"startup"}]})");
  engine->undeletable.push_back("old_name.json");
  boot();
  EXPECT_EQ(files(), (std::vector<std::string>{"new_name.json", "old_name.json"}));
  EXPECT_EQ(read("old_name.json"), "");

  reboot();
  EXPECT_EQ(names(), (std::vector<std::string>{"New Name"}));
}

TEST_F(Storage, SavesLeaveNoHalfWrittenFile) {
  boot();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Whole","triggers":[{"source":"startup"}]})")), 0u);
  EXPECT_EQ(files(true), (std::vector<std::string>{"whole.json"}));
}

// A rule is written before it is put in place, as the other stores do: a write the folder refuses
// adds nothing, and the rule that would not survive a reboot never runs.
TEST_F(Storage, AnUnwritableFolderRefusesTheRuleAndChangesNothing) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  boot();
  chmod(rules().c_str(), 0500);
  std::string error;
  EXPECT_EQ(
      engine->add_automation(
          rule(
              R"({"name":"Volatile","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})"),
          &error),
      0u);
  EXPECT_EQ(error, NOT_WRITTEN);
  EXPECT_EQ(engine->configs().size(), 0u);
  press(e.in1);
  EXPECT_FALSE(e.relay1.state);
  chmod(rules().c_str(), 0755);
  EXPECT_TRUE(files(true).empty());
}

// An update the folder refuses leaves the rule as it was: running, under its name, on flash.
TEST_F(Storage, AnUpdateTheFolderRefusesLeavesTheRuleAsItWas) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  boot();
  const uint32_t id = engine->add_automation(rule(PRESS_RELAY_1));
  ASSERT_NE(id, 0u);
  const std::string before = read("input_press.json");
  chmod(rules().c_str(), 0500);
  for (const char *name : {"Input press", "Renamed"}) {
    AutomationConfig changed = rule(
        R"({"name":"Input press","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})");
    changed.name = name;
    std::string error;
    EXPECT_FALSE(engine->update_automation(id, std::move(changed), &error)) << name;
    EXPECT_EQ(error, NOT_WRITTEN) << name;
  }
  chmod(rules().c_str(), 0755);
  EXPECT_EQ(names(), std::vector<std::string>{"Input press"});
  EXPECT_EQ(files(true), std::vector<std::string>{"input_press.json"});
  EXPECT_EQ(read("input_press.json"), before);
  press(e.in1);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_FALSE(e.relay2.state);
}

// A removal is done in memory whatever the flash does; it reports whether it lasts. A file that
// can be neither removed nor blanked brings the rule back at the next boot.
TEST_F(Storage, ARemovalThatCannotReachItsFileSaysSo) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root writes anywhere";
  boot();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Porch","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  chmod(rules().c_str(), 0500);
  chmod((rules() + "/porch.json").c_str(), 0444);
  bool persisted = true;
  EXPECT_TRUE(engine->remove_automation(id, &persisted));
  EXPECT_FALSE(persisted);
  EXPECT_TRUE(names().empty());
  chmod(rules().c_str(), 0755);
  chmod((rules() + "/porch.json").c_str(), 0644);
  reboot();
  EXPECT_EQ(names(), std::vector<std::string>{"Porch"});
}

// An allocator that refuses once it has handed out `cap` bytes, as a heap that runs out does.
struct CappedAllocator : ArduinoJson::Allocator {
  explicit CappedAllocator(size_t cap) : cap(cap) {}
  void *allocate(size_t size) override {
    if (this->used + size > this->cap)
      return nullptr;
    this->used += size;
    return malloc(size);
  }
  void deallocate(void *ptr) override { free(ptr); }
  void *reallocate(void *ptr, size_t size) override {
    if (this->used + size > this->cap)
      return nullptr;
    this->used += size;
    return realloc(ptr, size);
  }
  size_t cap;
  size_t used{0};
};

// A document the heap cut short still serializes, without the members it could not hold: written,
// it would come back at the next boot without actions or its condition. It is not written.
// An add or an update learns it when it measures the document, and is refused then, before the
// rule is built on the heap that ran out.
TEST_F(Storage, ADocumentTheHeapCutShortIsNotWritten) {
  boot();
  const uint32_t id = engine->add_automation(rule(PRESS_RELAY_1));
  ASSERT_NE(id, 0u);
  const std::string before = read("input_press.json");
  {
    CappedAllocator capped(64);
    engine->doc_allocator = &capped;
    std::string error;
    EXPECT_EQ(engine->add_automation(rule(R"({"name":"Other","triggers":[{"source":"startup"}]})"), &error), 0u);
    EXPECT_EQ(error, NOT_WRITTEN);
    EXPECT_TRUE(log().has(log().errors, "Refusing to add 'Other': its document did not fit the heap"));
    EXPECT_EQ(names(), std::vector<std::string>{"Input press"});
  }
  {
    CappedAllocator capped(64);
    engine->doc_allocator = &capped;
    std::string error;
    AutomationConfig changed = rule(PRESS_RELAY_1);
    changed.actions.clear();
    EXPECT_FALSE(engine->update_automation(id, std::move(changed), &error));
    EXPECT_EQ(error, NOT_WRITTEN);
    EXPECT_TRUE(log().has(log().errors, "its document did not fit the heap"));
    ASSERT_NE(config("Input press"), nullptr);
    EXPECT_EQ(config("Input press")->actions.size(), 1u);
  }
  {
    CappedAllocator capped(64);
    engine->doc_allocator = &capped;
    bool persisted = true;
    EXPECT_TRUE(engine->set_enable_automation(id, false, &persisted));
    EXPECT_FALSE(persisted);
    EXPECT_TRUE(log().has(log().errors, "Not writing 'Input press': its document did not fit the heap"));
  }
  engine->doc_allocator = nullptr;
  EXPECT_EQ(files(true), std::vector<std::string>{"input_press.json"});
  EXPECT_EQ(read("input_press.json"), before);
}

TEST_F(Storage, RefusesToRunOverAFolderItCannotRead) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root reads anywhere";
  chmod(rules().c_str(), 0000);
  boot();
  EXPECT_TRUE(engine->is_failed());
  EXPECT_TRUE(log().has(log().errors, "Cannot read"));
}

TEST_F(Storage, IdsWrapBeforeTheTimerRange) {
  write("top.json", R"({"id":268435455,"name":"Top","triggers":[{"source":"startup"}]})");
  write("noid.json", R"({"name":"No Id","triggers":[{"source":"startup"}]})");
  boot();
  EXPECT_EQ(id_of("Top"), 268435455u);
  EXPECT_EQ(id_of("No Id"), 1u);
  EXPECT_EQ(engine->add_automation(rule(R"({"name":"Next","triggers":[{"source":"startup"}]})")), 2u);
}

TEST_F(Storage, RulesCannotBeEditedFromADelayedStepEither) {
  write(
      "delayed.json",
      R"({"id":1,"name":"Delayed","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"delay","delay_ms":500},{"source":"switch","type":"turn_on","object_id":"relay_1"}]})");
  boot();
  bool removed = true;
  e.relay1.on_change = [&]() { removed = engine->remove_automation(1); };
  press(e.in1);
  ASSERT_EQ(engine->delays.size(), 1u);
  engine->fire_next();
  EXPECT_TRUE(e.relay1.state);
  EXPECT_FALSE(removed);
  EXPECT_EQ(engine->configs().size(), 1u);
}

TEST_F(Storage, AnIdTooLargeForATimerIsRestamped) {
  write("big.json", R"({"id":300000000,"name":"Big","triggers":[{"source":"startup"}]})");
  boot();
  EXPECT_EQ(id_of("Big"), 1u);
  EXPECT_NE(read("big.json").find(R"("id":1,)"), std::string::npos);
}

TEST_F(Storage, StartupRulesFireOnceTheEngineIsUp) {
  write(
      "boot.json",
      R"({"id":1,"name":"Boot","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})");
  boot();
  engine->rule(0)->on_startup();  // what setup() defers until every component is up
  EXPECT_TRUE(e.relay1.state);
}

// A rule on a config switch, such as the board's ESPHome OTA one, is not built, from a file or the
// API: it fares as a rule on a switch the device does not have.
TEST_F(Storage, ARuleOnAConfigSwitchIsAnOrphan) {
  static const char *const UNLOCK =
      R"({"id":1,"name":"Unlock","enabled":true,"mode":"single","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"turn_on","object_id":"config_switch"}]})";
  static const char *const UNLOCK_AGAIN =
      R"({"name":"Unlock again","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"turn_on","object_id":"config_switch"}]})";
  static const char *const WATCH =
      R"({"name":"Watch","triggers":[{"source":"switch","type":"turn_on","object_id":"config_switch"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  write("unlock.json", UNLOCK);
  boot();
  EXPECT_FALSE(built("Unlock"));
  EXPECT_EQ(read("unlock.json"), UNLOCK);
  EXPECT_TRUE(log().has(log().errors, "Automation 'Unlock': action cannot be built"));

  for (const char *json : {UNLOCK_AGAIN, WATCH})
    EXPECT_EQ(engine->add_automation(rule(json)), 0u) << json;
  EXPECT_EQ(files(), (std::vector<std::string>{"unlock.json"}));

  std::string on_relay = UNLOCK_AGAIN;
  const std::string config_switch = "config_switch";
  on_relay.replace(on_relay.find(config_switch), config_switch.size(), "relay_1");
  EXPECT_NE(engine->add_automation(rule(on_relay.c_str())), 0u);
}

TEST_F(Storage, RulesCannotBeEditedFromInsideTheirOwnAction) {
  write("input_press.json", PRESS_RELAY_1);
  boot();
  bool removed = true;
  e.relay1.on_change = [&]() { removed = engine->remove_automation(1); };
  press(e.in1);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_FALSE(removed);
  EXPECT_EQ(engine->configs().size(), 1u);
  EXPECT_TRUE(log().has(log().errors, "Rules cannot be edited from inside a rule's own action"));
  // Free again once the dispatch has returned.
  EXPECT_TRUE(engine->remove_automation(1));
}

// A rule is measured with the id its file is written with, up to nine digits: one that fits only
// under a short id is refused as too large, not as a write that failed.
TEST_F(Storage, AnAddIsMeasuredWithTheIdItIsWrittenWith) {
  write("top.json", R"({"id":99999999,"name":"Top","triggers":[{"source":"startup"}]})");
  boot();
  auto measure = [](AutomationConfig config) {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    config.serialize(obj);
    return measureJson(doc);
  };
  // Within the limits: a branch of long actions, the other grown by them, then startup triggers
  // until the file with id 0 is short of the ceiling by less than one, then a name that takes it to
  // the byte.
  auto make = [](size_t triggers, size_t else_actions) {
    auto list = [](const char *item, size_t count) {
      std::string out = "[";
      for (size_t i = 0; i < count; i++)
        out += (i ? "," : "") + std::string(item);
      return out + "]";
    };
    const char *const follow = R"({"source":"switch","type":"follow","object_id":"relay_1","invert":true})";
    return R"({"name":"w","triggers":)" + list(R"({"source":"startup"})", triggers) + R"(,"actions":)" +
           list(follow, MAX_ACTIONS) + R"(,"else_actions":)" + list(follow, else_actions) + "}";
  };
  size_t triggers = 1;
  size_t else_actions = 0;
  while (else_actions < MAX_ACTIONS && measure(rule(make(triggers, else_actions + 1).c_str())) <= 16384)
    else_actions++;
  while (triggers < MAX_TRIGGERS && measure(rule(make(triggers + 1, else_actions).c_str())) <= 16384)
    triggers++;
  ASSERT_LT(else_actions, MAX_ACTIONS);
  ASSERT_LT(triggers, MAX_TRIGGERS);
  AutomationConfig wide = rule(make(triggers, else_actions).c_str());
  wide.name = std::string(1 + 16384 - measure(wide), 'w');
  ASSERT_EQ(measure(wide), 16384u);
  std::string error;
  EXPECT_EQ(engine->add_automation(std::move(wide), &error), 0u);
  EXPECT_NE(error, NOT_WRITTEN);
  EXPECT_TRUE(log().has(log().errors, "does not fit a 16384 byte file"));
  EXPECT_EQ(files(), std::vector<std::string>{"top.json"});
}

TEST_F(Storage, RefusesARuleThatWouldNotFitItsFile) {
  boot();
  // Each action is about 60 bytes on disk, each trigger about 50: a rule at the limits passes the
  // 16 KiB the loader takes.
  auto list = [](const char *item, size_t count) {
    std::string out = "[";
    for (size_t i = 0; i < count; i++)
      out += (i ? "," : "") + std::string(item);
    return out + "]";
  };
  const char *const toggle = R"({"source":"switch","type":"toggle","object_id":"relay_1"})";
  const std::string json =
      R"({"name":"Huge","triggers":)" + list(R"({"source":"input","type":"press","object_id":"in_1"})", MAX_TRIGGERS) +
      R"(,"actions":)" + list(toggle, MAX_ACTIONS) + R"(,"else_actions":)" + list(toggle, MAX_ACTIONS) + "}";
  ASSERT_GT(json.size(), 16384u);
  EXPECT_EQ(engine->add_automation(rule(json.c_str())), 0u);
  EXPECT_TRUE(log().has(log().errors, "does not fit a 16384 byte file"));
  EXPECT_TRUE(files().empty());
  const uint32_t id = engine->add_automation(rule(R"({"name":"Small","triggers":[{"source":"startup"}]})"));
  ASSERT_NE(id, 0u);
  AutomationConfig huge = rule(json.c_str());
  huge.name = "Small";
  EXPECT_FALSE(engine->update_automation(id, huge));
  EXPECT_EQ(engine->configs().get_all_configs()[0].actions.size(), 0u);
}

static std::string numbered_rule(unsigned number, const char *enabled = "true") {
  return R"({"name":"Rule )" + std::to_string(number) + R"(","enabled":)" + enabled +
         R"(,"triggers":[{"source":"startup"}]})";
}

// An add stops at the limit with the reason; an edit, a rename among them, and a delete do not.
TEST_F(Storage, AnAddStopsAt32Rules) {
  static_assert(MAX_RULES_TO_ADD == 32);
  boot();
  std::string error;
  for (unsigned i = 1; i <= 32; i++)
    ASSERT_NE(engine->add_automation(rule(numbered_rule(i).c_str()), &error), 0u) << i << ": " << error;
  EXPECT_EQ(engine->add_automation(rule(numbered_rule(33).c_str()), &error), 0u);
  EXPECT_EQ(error, "This device allows 32 automations; delete one to add another");
  EXPECT_TRUE(log().has(log().errors, "Refusing to add 'Rule 33': already at the 32 automation limit"));
  EXPECT_EQ(files().size(), 32u);

  const uint32_t id = this->id_of("Rule 7");
  AutomationConfig renamed = rule(numbered_rule(7).c_str());
  renamed.name = "Rule seven";
  EXPECT_TRUE(engine->update_automation(id, renamed, &error)) << error;
  EXPECT_TRUE(engine->set_enable_automation(id, false));
  EXPECT_TRUE(engine->remove_automation(id));
  EXPECT_NE(engine->add_automation(rule(numbered_rule(33).c_str()), &error), 0u) << error;
  EXPECT_EQ(files().size(), 32u);
}

// The limit is the add's alone: a device that has more rules keeps them all at boot and edits
// them, and takes a new one only once deletes bring it under the limit.
TEST_F(Storage, TheBootLoadsMoreRulesThanAnAddTakes) {
  for (unsigned i = 1; i <= 40; i++)
    this->write(("rule_" + std::to_string(i) + ".json").c_str(), numbered_rule(i));
  boot();
  ASSERT_EQ(engine->configs().size(), 40u);
  EXPECT_TRUE(engine->not_loaded().empty());
  std::string error;
  EXPECT_EQ(engine->add_automation(rule(numbered_rule(41).c_str()), &error), 0u);
  EXPECT_EQ(error, TOO_MANY_RULES);

  EXPECT_TRUE(engine->update_automation(this->id_of("Rule 40"), rule(numbered_rule(40, "false").c_str()), &error))
      << error;
  EXPECT_TRUE(engine->set_enable_automation(this->id_of("Rule 39"), false));
  for (unsigned i = 1; i <= 8; i++)
    ASSERT_TRUE(engine->remove_automation(this->id_of(("Rule " + std::to_string(i)).c_str())));
  ASSERT_EQ(engine->configs().size(), 32u);
  EXPECT_EQ(engine->add_automation(rule(numbered_rule(41).c_str())), 0u);
  ASSERT_TRUE(engine->remove_automation(this->id_of("Rule 9")));
  EXPECT_NE(engine->add_automation(rule(numbered_rule(41).c_str()), &error), 0u) << error;
}

// The switch a rule toggles calls back into the engine from inside the action: a rule
// triggered by that switch restarts itself on every toggle, and only the bound ends it.
TEST_F(Storage, ARuleTogglingItsOwnTriggerStopsAtTheBound) {
  boot();
  ASSERT_NE(
      engine->add_automation(rule(
          R"({"name":"Self toggle","mode":"restart","triggers":[{"source":"switch","type":"state_change","object_id":"relay_1"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_1"}]})")),
      0u);
  e.relay1.turn_on();
  // The test's own write, then one toggle from each of the 8 dispatches the bound lets in.
  EXPECT_EQ(e.relay1.writes, 9);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_TRUE(log().has(log().warnings, "Automation 'Self toggle': events nested 8 deep"));
  EXPECT_FALSE(engine->rule(0)->is_running());
}

// Two rules each toggling the other's trigger take turns down the same stack; once the cut
// unwinds, nothing is left driving, so the rules can be edited again.
TEST_F(Storage, RulesTriggeringEachOtherStopAtTheBound) {
  boot();
  ASSERT_NE(
      engine->add_automation(rule(
          R"({"name":"Ping","mode":"restart","triggers":[{"source":"switch","type":"state_change","object_id":"relay_1"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})")),
      0u);
  ASSERT_NE(
      engine->add_automation(rule(
          R"({"name":"Pong","mode":"restart","triggers":[{"source":"switch","type":"state_change","object_id":"relay_2"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_1"}]})")),
      0u);
  e.relay1.turn_on();
  // Ping toggles at levels 1, 3, 5 and 7, Pong at 2, 4, 6 and 8.
  EXPECT_EQ(e.relay1.writes, 5);
  EXPECT_EQ(e.relay2.writes, 4);
  EXPECT_TRUE(log().has(log().warnings, "Automation 'Pong': events nested 8 deep"));
  EXPECT_NE(engine->add_automation(rule(R"({"name":"After","triggers":[{"source":"startup"}]})")), 0u);
}

// --- run now, and when a rule last ran ---

// Relay 1 on, a delay, relay 2 on; behind a condition that is false, with relay 2 on at once
// in its place.
static const char *const GATED =
    R"({"id":20,"name":"Gated","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"input","object_id":"in_2","state":"true"},"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"},{"source":"delay","delay_ms":5000},{"source":"switch","type":"turn_on","object_id":"relay_2"}],"else_actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})";

TEST_F(Storage, RunNowPlaysTheActionsWhateverTheCondition) {
  write("gated.json", GATED);
  boot();
  engine->uptime = 5000;
  EXPECT_EQ(engine->run_automation(20), RunResult::STARTED);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(e.relay2.writes, 0);
  EXPECT_TRUE(engine->is_running(20));
  EXPECT_EQ(config("Gated")->last_run_ms, optional<uint64_t>(5000));

  // Single mode: a second one waits for the first to end, and is not a run.
  engine->uptime = 6000;
  EXPECT_EQ(engine->run_automation(20), RunResult::ALREADY_RUNNING);
  EXPECT_TRUE(log().has(log().lines, "Automation 'Gated' is already running"));
  EXPECT_EQ(config("Gated")->last_run_ms, optional<uint64_t>(5000));
  ASSERT_TRUE(engine->fire_next());
  EXPECT_TRUE(e.relay2.state);
  EXPECT_FALSE(engine->is_running(20));
}

TEST_F(Storage, RunNowNeedsARuleThatIsBuilt) {
  write("orphan.json", ORPHAN);
  boot();
  const uint32_t orphan = id_of("Orphan");
  ASSERT_NE(orphan, 0u);
  EXPECT_EQ(engine->run_automation(orphan), RunResult::NOT_BUILT);
  EXPECT_EQ(engine->run_automation(99), RunResult::NOT_FOUND);
  EXPECT_FALSE(engine->is_running(orphan));
  EXPECT_FALSE(engine->is_running(99));
  EXPECT_FALSE(config("Orphan")->last_run_ms.has_value());
  EXPECT_EQ(e.relay1.writes, 0);
}

TEST_F(Storage, RunNowIsRefusedFromInsideARulesAction) {
  write("input_press.json", PRESS_RELAY_1);
  write(
      "other.json",
      R"({"id":21,"name":"Other","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}]})");
  boot();
  RunResult result = RunResult::STARTED;
  e.relay1.on_change = [&]() { result = engine->run_automation(21); };
  press(e.in1);
  EXPECT_EQ(result, RunResult::REFUSED);
  EXPECT_EQ(e.relay2.writes, 0);
  EXPECT_FALSE(config("Other")->last_run_ms.has_value());
}

// As from a trigger: the run is a rule's own dispatch, so its actions cannot edit the rules.
TEST_F(Storage, RulesCannotBeEditedFromInsideARunNow) {
  write("gated.json", GATED);
  boot();
  bool removed = true;
  e.relay1.on_change = [&]() { removed = engine->remove_automation(20); };
  EXPECT_EQ(engine->run_automation(20), RunResult::STARTED);
  EXPECT_FALSE(removed);
  EXPECT_EQ(engine->configs().size(), 1u);
}

TEST_F(Storage, ATriggeredRunIsStampedOnEitherBranch) {
  write("gated.json", GATED);
  boot();
  EXPECT_FALSE(config("Gated")->last_run_ms.has_value());

  // The condition is false: the else branch is a run all the same.
  engine->uptime = 1000;
  press(e.in1);
  EXPECT_TRUE(e.relay2.state);
  EXPECT_EQ(config("Gated")->last_run_ms, optional<uint64_t>(1000));

  e.in2.publish_state(true);
  engine->uptime = 2000;
  press(e.in1);
  EXPECT_TRUE(engine->is_running(20));
  EXPECT_EQ(config("Gated")->last_run_ms, optional<uint64_t>(2000));

  // Single mode ignores this one: no run, no stamp.
  engine->uptime = 3000;
  press(e.in1);
  EXPECT_EQ(config("Gated")->last_run_ms, optional<uint64_t>(2000));
}

TEST_F(Storage, TheStampOutlivesAnEditAndTheMillisWrap) {
  write("gated.json", GATED);
  boot();
  engine->uptime = UINT32_MAX - 10;
  press(e.in1);
  ASSERT_TRUE(engine->update_automation(
      20,
      rule(
          R"({"name":"Gated again","triggers":[{"source":"startup"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})")));
  EXPECT_EQ(config("Gated again")->last_run_ms, optional<uint64_t>(UINT32_MAX - 10));

  // Past 2^32 ms the stamp still reads as the moment it was.
  engine->uptime = uint64_t(UINT32_MAX) + 20000;
  EXPECT_EQ((engine->uptime - *config("Gated again")->last_run_ms) / 1000, 20u);
  EXPECT_EQ(engine->run_automation(20), RunResult::STARTED);
  EXPECT_EQ(config("Gated again")->last_run_ms, optional<uint64_t>(uint64_t(UINT32_MAX) + 20000));

  // A new rule has not run, whatever the config it came from says; nor has anything after a boot.
  AutomationConfig copied = *config("Gated again");
  copied.name = "Copy";
  ASSERT_NE(engine->add_automation(copied), 0u);
  EXPECT_FALSE(config("Copy")->last_run_ms.has_value());
  reboot();
  EXPECT_FALSE(config("Gated again")->last_run_ms.has_value());
}

// A run that has nothing to play has not run: the stamp says when the rule last did something.
TEST_F(Storage, ARunWithNothingToPlayIsNotStamped) {
  write(
      "no_else.json",
      R"({"id":30,"name":"No else","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"input","object_id":"in_2","state":"true"},"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})");
  write("empty.json", R"({"id":31,"name":"Empty","triggers":[{"source":"startup"}]})");
  boot();
  engine->uptime = 1000;
  press(e.in1);  // the condition is false, and there is no else branch
  EXPECT_EQ(e.relay1.writes, 0);
  EXPECT_FALSE(config("No else")->last_run_ms.has_value());
  EXPECT_EQ(engine->run_automation(31), RunResult::STARTED);
  EXPECT_FALSE(engine->is_running(31));
  EXPECT_FALSE(config("Empty")->last_run_ms.has_value());

  // The same rules with something to play are stamped.
  e.in2.publish_state(true);
  press(e.in1);
  EXPECT_EQ(config("No else")->last_run_ms, optional<uint64_t>(1000));
}

// An edit rebuilds the rule: the run it was playing stops, and when it last ran still holds.
TEST_F(Storage, AnEditStopsARunNowAndKeepsTheStamp) {
  write("gated.json", GATED);
  boot();
  engine->uptime = 4000;
  ASSERT_EQ(engine->run_automation(20), RunResult::STARTED);
  ASSERT_TRUE(engine->is_running(20));
  ASSERT_EQ(engine->delays.size(), 1u);

  engine->uptime = 6000;
  AutomationConfig edited = rule(GATED);
  edited.name = "Gated, edited";
  ASSERT_TRUE(engine->update_automation(20, edited));
  EXPECT_FALSE(engine->is_running(20));
  EXPECT_TRUE(engine->delays.empty());
  EXPECT_EQ(e.relay2.writes, 0);  // the step after the delay never plays
  EXPECT_EQ(config("Gated, edited")->last_run_ms, optional<uint64_t>(4000));
}

// The clock the device stamps with: milliseconds since boot in 64 bits, where millis() wraps.
TEST_F(Storage, TheStampClockIsTheOneThatDoesNotWrap) {
  const uint64_t before = millis_64();
  const uint64_t read = engine->AutomationStorage::uptime_ms();
  EXPECT_LE(before, read);
  EXPECT_LE(read, millis_64());
}

// --- condition triggers, through the entity callbacks the engine subscribes ---

// relay_2 counts the runs, relay_1 says which branch the last one took.
static const char *const COUNTED = R"(
    "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"},{"source":"switch","type":"toggle","object_id":"relay_2"}],
    "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"},{"source":"switch","type":"toggle","object_id":"relay_2"}]})";

static std::string watching(const char *name, const char *condition) {
  return std::string(R"({"name":")") + name + R"(","mode":"restart","triggers":[{"source":"condition"}],"condition":)" +
         condition + "," + COUNTED;
}

TEST_F(Storage, AConditionTriggerFiresWhenTheResultChanges) {
  start();
  ASSERT_NE(engine->add_automation(rule(watching("Inputs", R"({"type":"and","conditions":[
      {"type":"input","object_id":"in_1","state":"true"},{"type":"input","object_id":"in_2","state":"false"}]})")
                                            .c_str())),
            0u);
  // Added: once, with what the condition says now.
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_FALSE(e.relay1.state);

  e.in2.publish_state(true);  // still false
  e.in1.publish_state(true);  // still false: in_2 is on
  EXPECT_EQ(e.relay2.writes, 1);
  e.in2.publish_state(false);
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_TRUE(e.relay1.state);
  e.temp.publish_state(30);  // an entity it does not read
  EXPECT_EQ(e.relay2.writes, 2);
  e.in1.publish_state(false);
  EXPECT_EQ(e.relay2.writes, 3);
  EXPECT_FALSE(e.relay1.state);
}

TEST_F(Storage, AConditionTriggerFiresOnTheCrossingNotOnEveryReading) {
  start();
  ASSERT_NE(
      engine->add_automation(
          rule(watching("Hot", R"({"type":"temperature","object_id":"temp","temperature_type":"above","threshold":25})")
                   .c_str())),
      0u);
  EXPECT_EQ(e.relay2.writes, 1);  // no reading yet: false
  e.temp.publish_state(20);
  EXPECT_EQ(e.relay2.writes, 1);
  e.temp.publish_state(26);
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_TRUE(e.relay1.state);
  for (float reading : {27.0f, 30.0f, 26.0f, 30.0f})
    e.temp.publish_state(reading);
  EXPECT_EQ(e.relay2.writes, 2);
  e.temp.publish_state(25);  // above is strict
  EXPECT_EQ(e.relay2.writes, 3);
  EXPECT_FALSE(e.relay1.state);

  // A lost reading is outside every range: it ends a true result and holds a false one.
  e.temp.publish_state(NAN);
  EXPECT_EQ(e.relay2.writes, 3);
  e.temp.publish_state(26);
  EXPECT_EQ(e.relay2.writes, 4);
  e.temp.publish_state(NAN);
  EXPECT_EQ(e.relay2.writes, 5);
  EXPECT_FALSE(e.relay1.state);
}

TEST_F(Storage, AConditionTriggerReadsASwitch) {
  start();
  ASSERT_NE(
      engine->add_automation(rule(
          R"({"name":"Chain","triggers":[{"source":"condition"}],"condition":{"type":"switch","object_id":"relay_2","state":"true"},
                    "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
                    "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})")),
      0u);
  EXPECT_FALSE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 1);
  e.relay2.turn_on();
  EXPECT_TRUE(e.relay1.state);
  e.relay2.turn_on();  // no change, no callback
  e.relay2.turn_off();
  EXPECT_FALSE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 3);
}

// Nothing runs before the startup event, and what happens before it is not missed: a rule loaded
// at boot and one added before the event both start with it, once.
TEST_F(Storage, AConditionTriggerStartsWatchingAtStartup) {
  write("pump.json", watching("Pump", R"({"type":"input","object_id":"in_1"})"));
  std::string off = watching("Off", R"({"type":"input","object_id":"in_2"})");
  off.replace(off.find(R"("mode")"), 0, R"("enabled":false,)");
  write("off.json", off);
  boot();
  ASSERT_TRUE(built("Pump"));
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 0);
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Early","triggers":[{"source":"condition"}],
      "condition":{"type":"input","object_id":"in_2","state":"false"},
      "actions":[{"source":"switch","type":"toggle","object_id":"boiler"}]})")),
            0u);
  EXPECT_EQ(e.boiler.writes, 0);

  engine->startup();
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(e.boiler.writes, 1);
  e.in2.publish_state(true);  // the disabled rule's input; Early's goes false, its else is empty
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_EQ(e.boiler.writes, 1);
  e.in1.publish_state(false);
  EXPECT_EQ(e.relay2.writes, 2);
}

TEST_F(Storage, AConditionTriggerStartsOverWhenUpdatedOrEnabled) {
  start();
  const uint32_t id = engine->add_automation(rule(watching("Pump", R"({"type":"input","object_id":"in_1"})").c_str()));
  ASSERT_NE(id, 0u);
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_FALSE(e.relay1.state);

  // An update is a new rule: it fires with what its own condition says now.
  ASSERT_TRUE(engine->update_automation(
      id, rule(watching("Pump", R"({"type":"input","object_id":"in_1","state":"false"})").c_str())));
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_TRUE(e.relay1.state);

  ASSERT_TRUE(engine->set_enable_automation(id, false));
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 2);
  ASSERT_TRUE(engine->set_enable_automation(id, true));
  EXPECT_EQ(e.relay2.writes, 3);
  EXPECT_FALSE(e.relay1.state);
  ASSERT_TRUE(engine->set_enable_automation(id, true));
  EXPECT_EQ(e.relay2.writes, 3);
}

// (start OR relay) AND NOT stop: the relay holds itself on after start is let go, and stop
// turns it off even while start is held.
TEST_F(Storage, ALatchHoldsItself) {
  start();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Latch","triggers":[{"source":"condition"}],
      "condition":{"type":"and","conditions":[
        {"type":"or","conditions":[{"type":"input","object_id":"in_1"},{"type":"switch","object_id":"relay_1"}]},
        {"type":"input","object_id":"in_2","state":"false"}]},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})")),
            0u);
  EXPECT_EQ(e.relay1.writes, 1);
  e.in1.publish_state(true);
  EXPECT_TRUE(e.relay1.state);
  e.in1.publish_state(false);
  EXPECT_TRUE(e.relay1.state);
  // The relay's own change came back through the condition without firing again.
  EXPECT_EQ(e.relay1.writes, 2);
  e.in2.publish_state(true);
  EXPECT_FALSE(e.relay1.state);
  e.in2.publish_state(false);
  EXPECT_FALSE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 3);

  // Stop wins over a start held down; let go, the held start turns the relay on again.
  e.in1.publish_state(true);
  EXPECT_TRUE(e.relay1.state);
  e.in2.publish_state(true);
  EXPECT_FALSE(e.relay1.state);
  e.in2.publish_state(false);
  EXPECT_TRUE(e.relay1.state);
  e.in1.publish_state(false);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 6);
  EXPECT_TRUE(log().warnings.empty());
}

TEST_F(Storage, AConditionTriggerSitsBesideOtherTriggers) {
  start();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Both","triggers":[{"source":"condition"},
      {"source":"input","type":"press","object_id":"in_1"}],"condition":{"type":"input","object_id":"in_2"},
      "actions":[{"source":"switch","type":"toggle","object_id":"relay_1"}],
      "else_actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})")),
            0u);
  EXPECT_EQ(e.relay2.writes, 1);
  press(e.in1);  // the press, gated by the condition; the result did not move
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_EQ(e.relay1.writes, 0);
  e.in2.publish_state(true);  // the result moved
  EXPECT_EQ(e.relay1.writes, 1);
  press(e.in1);
  EXPECT_EQ(e.relay1.writes, 2);
  EXPECT_EQ(e.relay2.writes, 2);
}

// relay = NOT relay never settles; the bound stops it instead of the stack.
static const char *const NOT_RELAY = R"({"name":"Not relay","mode":"restart","triggers":[{"source":"condition"}],
    "condition":{"type":"switch","object_id":"relay_1","state":"false"},
    "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
    "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})";

TEST_F(Storage, AConditionThatContradictsItsOwnActionStopsAtTheBound) {
  start();
  ASSERT_NE(engine->add_automation(rule(NOT_RELAY)), 0u);
  // The add's own start is one level deep, so seven nested dispatches each flip it once more.
  EXPECT_EQ(e.relay1.writes, 8);
  EXPECT_TRUE(log().has(log().warnings, "Automation 'Not relay': events nested 8 deep"));
  EXPECT_FALSE(engine->rule(0)->is_running());
}

// The loop's rules take the result the bound left them with: an unrelated event leaves them be,
// a real change of the result sets them off again, and that is cut again.
TEST_F(Storage, AfterTheBoundOnlyARealChangeSetsTheLoopOffAgain) {
  start();
  ASSERT_NE(engine->add_automation(rule(NOT_RELAY)), 0u);
  ASSERT_NE(
      engine->add_automation(rule(
          R"({"name":"Press","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})")),
      0u);
  EXPECT_EQ(e.relay1.writes, 8);
  EXPECT_FALSE(e.relay1.state);

  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_EQ(e.relay1.writes, 8);
  EXPECT_EQ(log().count(log().warnings, "events nested 8 deep"), 1u);

  e.relay1.turn_on();  // from outside: the result moved
  EXPECT_EQ(e.relay1.writes, 17);
  EXPECT_EQ(log().count(log().warnings, "Automation 'Not relay': events nested 8 deep"), 2u);
  e.in1.publish_state(false);
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_EQ(e.relay1.writes, 17);
}

// relay_1 = NOT relay_2 and relay_2 = relay_1: the rule the bound stopped is not the only one
// left with an old result.
TEST_F(Storage, AfterTheBoundTwoRulesInALoopStayPut) {
  start();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Copy","mode":"restart","triggers":[{"source":"condition"}],
      "condition":{"type":"switch","object_id":"relay_1","state":"true"},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_2"}]})")),
            0u);
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Negate","mode":"restart","triggers":[{"source":"condition"}],
      "condition":{"type":"switch","object_id":"relay_2","state":"false"},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})")),
            0u);
  ASSERT_NE(engine->add_automation(rule(
                R"({"name":"Listen","triggers":[{"source":"input","type":"press","object_id":"in_1"}],"actions":[]})")),
            0u);
  EXPECT_EQ(log().count(log().warnings, "events nested 8 deep"), 1u);
  const int writes1 = e.relay1.writes;
  const int writes2 = e.relay2.writes;

  e.in1.publish_state(true);
  e.in1.publish_state(false);
  EXPECT_EQ(e.relay1.writes, writes1);
  EXPECT_EQ(e.relay2.writes, writes2);
  EXPECT_EQ(log().count(log().warnings, "events nested 8 deep"), 1u);
}

// The plain state callback leaves out an input's first state when it does not trigger on it;
// a condition still reads it.
TEST_F(Storage, AConditionTriggerSeesAnInputsFirstState) {
  e.in1.invalidate_state();
  e.in1.set_trigger_on_initial_state(false);
  start();
  ASSERT_NE(engine->add_automation(rule(watching("Pump", R"({"type":"input","object_id":"in_1"})").c_str())), 0u);
  EXPECT_EQ(e.relay2.writes, 1);  // no state yet: off
  EXPECT_FALSE(e.relay1.state);
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_TRUE(e.relay1.state);
}

// ...and every loss of state, which reads as off.
TEST_F(Storage, AConditionTriggerSeesAnInputLoseItsState) {
  start();
  ASSERT_NE(engine->add_automation(rule(watching("Pump", R"({"type":"input","object_id":"in_1"})").c_str())), 0u);
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_TRUE(e.relay1.state);
  e.in1.invalidate_state();
  EXPECT_EQ(e.relay2.writes, 3);
  EXPECT_FALSE(e.relay1.state);
  e.in1.publish_state(false);  // still off
  EXPECT_EQ(e.relay2.writes, 3);
  e.in1.publish_state(true);
  EXPECT_EQ(e.relay2.writes, 4);
}

// The start an add, an update or an enable makes runs as any rule's action does: an edit from
// inside it is refused.
TEST_F(Storage, AConditionTriggersStartRefusesAnEdit) {
  start();
  uint32_t inner = 1;
  int attempts = 0;
  // A new name each time, so one that got through cannot make the next fail on a clash.
  e.relay1.on_change = [&]() {
    const std::string json =
        R"({"name":"Inner )" + std::to_string(++attempts) + R"(","triggers":[{"source":"startup"}]})";
    inner = engine->add_automation(rule(json.c_str()));
  };
  const uint32_t id =
      engine->add_automation(rule(watching("Pump", R"({"type":"input","object_id":"in_1","state":"false"})").c_str()));
  ASSERT_NE(id, 0u);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(inner, 0u);

  inner = 1;
  ASSERT_TRUE(engine->update_automation(id, rule(watching("Pump", R"({"type":"input","object_id":"in_1"})").c_str())));
  EXPECT_FALSE(e.relay1.state);
  EXPECT_EQ(inner, 0u);

  inner = 1;
  ASSERT_TRUE(engine->set_enable_automation(id, false));
  e.in1.publish_state(true);
  ASSERT_TRUE(engine->set_enable_automation(id, true));
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(inner, 0u);
  EXPECT_EQ(attempts, 3);
  EXPECT_EQ(names(), std::vector<std::string>{"Pump"});
  EXPECT_EQ(log().count(log().errors, "Rules cannot be edited from inside a rule's own action"), 3u);
}

// Each branch waits before it drives the target.
static std::string delayed(const char *mode, const char *target = "relay_1") {
  return std::string(R"({"name":"Delayed","mode":")") + mode +
         R"(","triggers":[{"source":"condition"}],"condition":{"type":"input","object_id":"in_1"},)"
         R"("actions":[{"source":"delay","delay_ms":500},{"source":"switch","type":"turn_on","object_id":")" +
         target +
         R"("}],"else_actions":[{"source":"delay","delay_ms":500},{"source":"switch","type":"turn_off","object_id":")" +
         target + R"("}]})";
}

TEST_F(Storage, InSingleAChangeDuringADelayIsLost) {
  start();
  ASSERT_NE(engine->add_automation(rule(delayed("single").c_str())), 0u);
  ASSERT_EQ(engine->delays.size(), 1u);
  e.in1.publish_state(true);
  EXPECT_EQ(engine->delays.size(), 1u);
  ASSERT_TRUE(engine->fire_next());
  EXPECT_FALSE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 1);
  EXPECT_FALSE(engine->fire_next());
}

TEST_F(Storage, InRestartAChangeDuringADelayStartsOver) {
  start();
  ASSERT_NE(engine->add_automation(rule(delayed("restart").c_str())), 0u);
  ASSERT_EQ(engine->delays.size(), 1u);
  e.in1.publish_state(true);
  ASSERT_EQ(engine->delays.size(), 1u);
  ASSERT_TRUE(engine->fire_next());
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 1);
  EXPECT_FALSE(engine->fire_next());
}

TEST_F(Storage, AnUpdateTakesThePendingDelayWithTheOldRule) {
  start();
  const uint32_t id = engine->add_automation(rule(delayed("restart").c_str()));
  ASSERT_NE(id, 0u);
  ASSERT_EQ(engine->delays.size(), 1u);
  ASSERT_TRUE(engine->update_automation(id, rule(delayed("restart", "relay_2").c_str())));
  ASSERT_EQ(engine->delays.size(), 1u);  // the new rule's own start
  ASSERT_TRUE(engine->fire_next());
  EXPECT_EQ(e.relay1.writes, 0);
  EXPECT_EQ(e.relay2.writes, 1);
  EXPECT_FALSE(engine->fire_next());
}

TEST_F(Storage, ConditionRulesChainThroughARelay) {
  start();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"First","triggers":[{"source":"condition"}],
      "condition":{"type":"input","object_id":"in_1"},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})")),
            0u);
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Second","triggers":[{"source":"condition"}],
      "condition":{"type":"switch","object_id":"relay_1"},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_2"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_2"}]})")),
            0u);
  e.in1.publish_state(true);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_TRUE(e.relay2.state);
  e.in1.publish_state(false);
  EXPECT_FALSE(e.relay1.state);
  EXPECT_FALSE(e.relay2.state);
  // Each start and each change once.
  EXPECT_EQ(e.relay1.writes, 3);
  EXPECT_EQ(e.relay2.writes, 3);
  EXPECT_TRUE(log().warnings.empty());
}

// Refused with the reason, which the editor shows; a file holding one is kept as written.
TEST_F(Storage, AConditionTriggerWithoutAConditionIsRefused) {
  const char *bare =
      R"({"id":1,"name":"Bare","triggers":[{"source":"startup"},{"source":"condition"}],"actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}]})";
  write("bare.json", bare);
  start();
  EXPECT_FALSE(built("Bare"));
  EXPECT_EQ(config("Bare")->build_error, "Trigger 2: no condition to watch");
  EXPECT_TRUE(log().has(log().errors, "Automation 'Bare': a condition trigger needs a condition"));
  EXPECT_EQ(read("bare.json"), bare);

  AutomationConfig config = rule(bare);
  config.name = "Bare too";
  std::string error;
  EXPECT_EQ(engine->add_automation(config, &error), 0u);
  EXPECT_EQ(error, "Trigger 2: no condition to watch");
  EXPECT_EQ(files(), (std::vector<std::string>{"bare.json"}));
  error.clear();
  EXPECT_FALSE(engine->update_automation(1, rule(bare), &error));
  EXPECT_EQ(error, "Trigger 2: no condition to watch");
  EXPECT_EQ(read("bare.json"), bare);
  EXPECT_FALSE(e.relay1.state);
}

TEST_F(Storage, DumpConfigNamesTheConditionTrigger) {
  start();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Dump","triggers":[{"source":"condition"}],
      "condition":{"type":"switch","object_id":"relay_2","state":"false"}})")),
            0u);
  engine->dump_config();
  EXPECT_TRUE(log().has(log().lines, "Trigger: condition"));
  char line[64];
  snprintf(line, sizeof(line), "Condition: switch 0x%08X is false", static_cast<unsigned>(fnv1_hash("relay_2")));
  EXPECT_TRUE(log().has(log().lines, line));
}

// Its start is a run like any other: the list's "last ran" counts it when it plays something.
TEST_F(Storage, AConditionTriggersStartIsARun) {
  start();
  engine->uptime = 5000;
  const uint32_t plays =
      engine->add_automation(rule(watching("Plays", R"({"type":"input","object_id":"in_1"})").c_str()));
  ASSERT_NE(plays, 0u);
  ASSERT_TRUE(config("Plays")->last_run_ms.has_value());
  EXPECT_EQ(*config("Plays")->last_run_ms, 5000u);
  // False, with nothing to play on false: no run.
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Quiet","triggers":[{"source":"condition"}],
      "condition":{"type":"input","object_id":"in_2"},"actions":[{"source":"switch","type":"turn_on","object_id":"boiler"}]})")),
            0u);
  EXPECT_FALSE(config("Quiet")->last_run_ms.has_value());
  engine->uptime = 9000;
  e.in2.publish_state(true);
  ASSERT_TRUE(config("Quiet")->last_run_ms.has_value());
  EXPECT_EQ(*config("Quiet")->last_run_ms, 9000u);
}

// Run now plays the branch the condition gives now and carries that result, enabled or not; the
// rule's watch is left as it was.
TEST_F(Storage, RunNowPlaysTheBranchTheConditionGives) {
  start();
  const uint32_t id = engine->add_automation(rule(R"({"name":"Mirror","triggers":[{"source":"condition"}],
      "condition":{"type":"input","object_id":"in_1"},
      "actions":[{"source":"switch","type":"follow","object_id":"relay_1"},{"source":"switch","type":"toggle","object_id":"boiler"}],
      "else_actions":[{"source":"switch","type":"follow","object_id":"relay_1"},{"source":"switch","type":"toggle","object_id":"relay_2"}]})"));
  ASSERT_NE(id, 0u);
  EXPECT_EQ(e.relay2.writes, 1);  // the start: false
  e.relay1.turn_on();             // moved from elsewhere
  EXPECT_EQ(engine->run_automation(id), RunResult::STARTED);
  EXPECT_FALSE(e.relay1.state);  // the follow copied false
  EXPECT_EQ(e.relay2.writes, 2);
  EXPECT_EQ(e.boiler.writes, 0);

  ASSERT_TRUE(engine->set_enable_automation(id, false));
  e.in1.publish_state(true);
  EXPECT_EQ(e.boiler.writes, 0);
  EXPECT_EQ(engine->run_automation(id), RunResult::STARTED);
  EXPECT_TRUE(e.relay1.state);
  EXPECT_EQ(e.boiler.writes, 1);
  EXPECT_EQ(e.relay2.writes, 2);
  e.in1.publish_state(false);  // disabled: no watch
  EXPECT_TRUE(e.relay1.state);
}

// Stands in for climate_hub: holds the switches the case puts in the table, by name.
class TableHolder : public switch_hold::SwitchHolder {
 public:
  std::map<const switch_::Switch *, std::string> held;
  std::string holder_of(const switch_::Switch *sw) const override {
    auto it = this->held.find(sw);
    return it == this->held.end() ? std::string() : it->second;
  }
};

// A relay a running thermostat held is left alone; when the thermostat lets it go, the rule
// applies the result it has now to it at once, as an input binding's follow does.
TEST_F(Storage, ARelayAThermostatLetsGoTakesTheCurrentResult) {
  TableHolder holder;
  switch_hold::set_holder(&holder);
  // Gone with the case, whichever way it ends.
  std::unique_ptr<TableHolder, void (*)(TableHolder *)> registered(
      &holder, [](TableHolder *) { switch_hold::set_holder(nullptr); });
  holder.held[&e.relay1] = "Living room";
  start();
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Mirror","triggers":[{"source":"condition"}],
      "condition":{"type":"input","object_id":"in_1"},
      "actions":[{"source":"switch","type":"turn_on","object_id":"relay_1"}],
      "else_actions":[{"source":"switch","type":"turn_off","object_id":"relay_1"}]})")),
            0u);
  // A rule that drives something else, and one that does not follow a condition: neither moves.
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Other","triggers":[{"source":"condition"}],
      "condition":{"type":"input","object_id":"in_1"},
      "actions":[{"source":"switch","type":"toggle","object_id":"boiler"}],
      "else_actions":[{"source":"switch","type":"toggle","object_id":"boiler"}]})")),
            0u);
  ASSERT_NE(engine->add_automation(rule(R"({"name":"Event",
      "triggers":[{"source":"input","type":"press","object_id":"in_1"}],
      "actions":[{"source":"switch","type":"toggle","object_id":"relay_2"}]})")),
            0u);
  e.relay1.publish_state(true);  // where the thermostat put it
  e.in1.publish_state(true);
  e.in1.publish_state(false);
  EXPECT_EQ(e.relay1.writes, 0);
  const int boiler = e.boiler.writes;
  const int relay2 = e.relay2.writes;

  holder.held.clear();
  switch_hold::notify_released(&e.relay1);
  EXPECT_FALSE(e.relay1.state);
  EXPECT_EQ(e.relay1.writes, 1);
  EXPECT_EQ(e.boiler.writes, boiler);
  EXPECT_EQ(e.relay2.writes, relay2);
}

// --- The heap floor (#403) ---

// A save takes the config, the rule built from it and the document its file is written from, and
// leaves SAVE_HEAP_KEEP_BYTES besides: a heap one byte short of that is refused with the reason.
TEST_F(Storage, ASaveTheHeapCannotTakeIsRefused) {
  // As the engine reads the heap, from the bench's figures (#452).
  static_assert(SAVE_HEAP_KEEP_BYTES == 64 * 1024);
  boot();
  AutomationConfig first = this->rule(PRESS_RELAY_1);
  const size_t need = SAVE_HEAP_KEEP_BYTES + SAVE_HEAP_FACTOR * first.heap_bytes();
  size_t free = need - 1;
  size_t largest = SIZE_MAX;
  this->engine->heap = [&]() { return HeapRoom{free, largest}; };

  std::string error;
  log().clear();
  EXPECT_EQ(this->engine->add_automation(std::move(first), &error), 0u);
  EXPECT_EQ(error, NO_MEMORY_TO_SAVE);
  EXPECT_TRUE(this->files().empty());
  EXPECT_EQ(this->engine->configs().size(), 0u);
  // The log says how short it was, in one warning and no error besides.
  EXPECT_EQ(log().warnings.size(), 1u);
  EXPECT_TRUE(log().errors.empty());
  EXPECT_TRUE(log().has(log().warnings, ("Not enough free memory to save 'Input press' (" + std::to_string(need - 1) +
                                         " bytes free, " + std::to_string(need) + " needed; largest block " +
                                         std::to_string(static_cast<unsigned>(SIZE_MAX)) + ", ")
                                            .c_str()));

  free = need;
  const uint32_t id = this->engine->add_automation(this->rule(PRESS_RELAY_1));
  ASSERT_GT(id, 0u);
  const std::string written = this->read("input_press.json");

  // An update that grows the rule is weighed the same way, the rule and its file left as they were.
  free = SAVE_HEAP_KEEP_BYTES;
  AutomationConfig grown = this->rule(PRESS_RELAY_1);
  grown.actions.resize(8);
  error.clear();
  log().clear();
  EXPECT_FALSE(this->engine->update_automation(id, std::move(grown), &error));
  EXPECT_EQ(error, NO_MEMORY_TO_SAVE);
  EXPECT_EQ(log().warnings.size(), 1u);
  EXPECT_TRUE(log().errors.empty());
  EXPECT_EQ(this->read("input_press.json"), written);
  // One that holds no more than the rule it replaces takes no room, as for a schedule.
  AutomationConfig off = this->rule(PRESS_RELAY_1);
  off.enabled = false;
  EXPECT_TRUE(this->engine->update_automation(id, std::move(off), &error)) << error;
  EXPECT_EQ(this->names(), std::vector<std::string>{"Input press"});
  // What the rule it replaces frees is counted: one that grows a little goes through on a heap where
  // an add of its size would not, and one byte less refuses it.
  auto bigger = [this]() {
    AutomationConfig config = this->rule(PRESS_RELAY_1);
    config.actions.assign(6, config.actions.front());
    return config;
  };
  const size_t stored = this->config("Input press")->own_heap_bytes();
  ASSERT_GT(bigger().heap_bytes(), stored);
  free = SAVE_HEAP_KEEP_BYTES + SAVE_HEAP_FACTOR * bigger().heap_bytes() - stored - 1;
  error.clear();
  EXPECT_FALSE(this->engine->update_automation(id, bigger(), &error));
  EXPECT_EQ(error, NO_MEMORY_TO_SAVE);
  // Its log weighs the free memory against the need less what the replaced rule frees.
  EXPECT_TRUE(log().has(log().warnings, ("Not enough free memory to save 'Input press' (" + std::to_string(free) +
                                         " bytes free, " + std::to_string(free + 1) + " needed; ")
                                            .c_str()));
  free++;
  EXPECT_TRUE(this->engine->update_automation(id, bigger(), &error)) << error;
  // A heap with no end, as the host's reads, takes one that grows: what the replaced rule frees is
  // added to it without wrapping.
  free = SIZE_MAX;
  AutomationConfig more = this->rule(PRESS_RELAY_1);
  more.actions.assign(16, more.actions.front());
  ASSERT_GT(more.heap_bytes(), this->config("Input press")->heap_bytes());
  EXPECT_TRUE(this->engine->update_automation(id, std::move(more), &error)) << error;

  // A name no block can hold is refused whatever the total: the longest string a save holds. Of
  // four-byte characters, so it is longer than the rule's lists.
  free = SIZE_MAX;
  std::string long_name;
  for (size_t i = 0; i < NAME_MAX_LENGTH; i++)
    long_name += "\xF0\x9F\x98\x80";
  ASSERT_GT(long_name.size(), sizeof(CompiledTrigger));
  auto named = [this, &long_name]() {
    AutomationConfig config = this->rule(PRESS_RELAY_1);
    config.name = long_name;
    return config;
  };
  largest = long_name.size();
  error.clear();
  EXPECT_EQ(this->engine->add_automation(named(), &error), 0u);
  EXPECT_EQ(error, NO_MEMORY_TO_SAVE);
  EXPECT_TRUE(log().has(log().warnings, ("largest block " + std::to_string(long_name.size()) + ", " +
                                         std::to_string(long_name.size() + 1) + " needed)")
                                            .c_str()));
  EXPECT_EQ(this->engine->configs().size(), 1u);
  largest++;
  EXPECT_GT(this->engine->add_automation(named(), &error), 0u) << error;
}

// The rule stored keeps its file, and its build error when it has one, and the config of an update
// has neither yet: what each holds of its own is compared, so a rule that grows by less than its
// file's block is weighed all the same.
TEST_F(Storage, AnUpdateIsWeighedOnWhatItHoldsOfItsOwn) {
  boot();
  AutomationConfig first = this->rule(PRESS_RELAY_1);
  first.name = std::string(NAME_MAX_LENGTH - 8, 'n');
  const uint32_t id = this->engine->add_automation(std::move(first));
  ASSERT_GT(id, 0u);
  const AutomationConfig *stored = this->config(std::string(NAME_MAX_LENGTH - 8, 'n'));
  ASSERT_NE(stored, nullptr);
  AutomationConfig longer = this->rule(PRESS_RELAY_1);
  longer.name = std::string(NAME_MAX_LENGTH - 1, 'n');
  ASSERT_GT(longer.own_heap_bytes(), stored->own_heap_bytes());
  // Counted with the stored file, the config would read as no larger than the rule it replaces.
  ASSERT_LE(longer.heap_bytes(), stored->heap_bytes());
  this->engine->heap = []() { return HeapRoom{SAVE_HEAP_KEEP_BYTES, SIZE_MAX}; };
  std::string error;
  EXPECT_FALSE(this->engine->update_automation(id, std::move(longer), &error));
  EXPECT_EQ(error, NO_MEMORY_TO_SAVE);

  // A build error is the engine's too.
  AutomationConfig failed = this->rule(PRESS_RELAY_1);
  failed.build_error = std::string(60, 'e');
  EXPECT_EQ(failed.own_heap_bytes(), this->rule(PRESS_RELAY_1).own_heap_bytes());
}

// Past the floor the boot leaves the rest of the files on flash, unread and unchanged: their names
// are listed, and an add is refused while any waits, since it would take a place before some of
// them at the next boot. A boot with the room loads them all.
TEST_F(Storage, TheBootLeavesWhatTheHeapCannotTakeOnFlash) {
  static const char *const LATER =
      R"({"id":3,"name":"Later","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})";
  static const char *const LAST =
      R"({"id":4,"name":"Last","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})";
  this->write("a_press.json", PRESS_RELAY_1);
  this->write(
      "b_click.json",
      R"({"id":2,"name":"B click","triggers":[{"source":"input","type":"click","object_id":"in_1"}],"actions":[]})");
  // Not the file its name maps to: a loaded rule would move, one left on flash stays put.
  this->write("c Later.json", LATER);
  this->write("d_last.json", LAST);
  // Two checks a loaded file, before and after: the fifth, before the third file, finds the heap short;
  // the next would find it free again.
  int checks = 0;
  this->engine->heap = [&]() {
    checks++;
    return checks == 5 ? HeapRoom{LOAD_HEAP_FLOOR_BYTES, SIZE_MAX} : HeapRoom{SIZE_MAX, SIZE_MAX};
  };

  boot();
  EXPECT_EQ(checks, 5);
  EXPECT_EQ(this->names(), (std::vector<std::string>{"Input press", "B click"}));
  EXPECT_TRUE(this->built("Input press"));
  // Once the heap ran short the rest stay on flash too, so which rules run does not depend on size.
  EXPECT_EQ(this->engine->left_on_flash(), (std::vector<std::string>{"c Later.json", "d_last.json"}));
  EXPECT_EQ(this->read("c Later.json"), LATER);
  EXPECT_EQ(this->read("d_last.json"), LAST);
  EXPECT_TRUE(log().has(log().warnings, "'c Later.json' left on flash"));

  std::string error;
  EXPECT_EQ(this->engine->add_automation(this->rule(R"({"name":"New","triggers":[{"source":"startup"}]})"), &error),
            0u);
  EXPECT_EQ(error, this->engine->files_wait_reason());
  EXPECT_EQ(error, "2 saved rules were not loaded for lack of memory; delete them, or make room and restart, before "
                   "adding or renaming a rule");
  // The rules that run are changed and deleted as before, but for a rename to another file: past the
  // files that wait, the next boot would leave the rule on flash and load one of them in its stead.
  const uint32_t press = this->id_of("Input press");
  AutomationConfig renamed = this->rule(PRESS_RELAY_1);
  renamed.name = "Zone press";
  error.clear();
  EXPECT_FALSE(this->engine->update_automation(press, std::move(renamed), &error));
  EXPECT_EQ(error, this->engine->files_wait_reason());
  AutomationConfig edited = this->rule(PRESS_RELAY_1);
  edited.actions.clear();
  EXPECT_TRUE(this->engine->update_automation(press, std::move(edited), &error)) << error;
  EXPECT_TRUE(this->engine->set_enable_automation(this->id_of("B click"), false));
  EXPECT_TRUE(this->engine->remove_automation(this->id_of("B click")));
  // A rule loaded from a file named after something else stays in it meanwhile, for the same reason.
  EXPECT_EQ(this->files(), (std::vector<std::string>{"a_press.json", "c Later.json", "d_last.json"}));
  this->engine->dump_config();
  EXPECT_TRUE(log().has(log().lines, "Left on flash for lack of memory: 2"));

  reboot();
  EXPECT_EQ(this->engine->configs().size(), 3u);
  EXPECT_TRUE(this->engine->left_on_flash().empty());
  EXPECT_TRUE(this->built("Later"));
  EXPECT_EQ(this->files(), (std::vector<std::string>{"input_press.json", "last.json", "later.json"}));
}

// The file API deletes a file that waits, or moves it out of the folder, without the engine: what
// waits follows the folder, in its order, and once none does an add goes through without a restart.
TEST_F(Storage, AFileThatWaitsDroppedOverTheFileApiHoldsNoAddBack) {
  this->write("a_press.json", PRESS_RELAY_1);
  this->write("b_click.json", R"({"id":2,"name":"B click","triggers":[{"source":"startup"}],"actions":[]})");
  this->write("c_last.json", R"({"id":3,"name":"Last","triggers":[{"source":"startup"}],"actions":[]})");
  this->engine->heap = []() { return HeapRoom{LOAD_HEAP_FLOOR_BYTES - 1, SIZE_MAX}; };
  boot();
  ASSERT_EQ(this->engine->left_on_flash(), (std::vector<std::string>{"a_press.json", "b_click.json", "c_last.json"}));
  this->engine->heap = nullptr;

  ASSERT_EQ(remove((this->rules() + "/b_click.json").c_str()), 0);
  EXPECT_EQ(this->engine->left_on_flash(), (std::vector<std::string>{"a_press.json", "c_last.json"}));
  ASSERT_EQ(rename((this->rules() + "/a_press.json").c_str(), (this->backend.path + "/a_press.json").c_str()), 0);
  EXPECT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"c_last.json"});
  std::string error;
  EXPECT_EQ(this->engine->add_automation(this->rule(R"({"name":"New","triggers":[{"source":"startup"}]})"), &error),
            0u);
  EXPECT_EQ(error, "1 saved rule was not loaded for lack of memory; delete it, or make room and restart, before "
                   "adding or renaming a rule");

  ASSERT_EQ(remove((this->rules() + "/c_last.json").c_str()), 0);
  EXPECT_TRUE(this->engine->files_wait_reason().empty());
  EXPECT_GT(this->engine->add_automation(this->rule(R"({"name":"New","triggers":[{"source":"startup"}]})"), &error), 0u)
      << error;
  remove((this->backend.path + "/a_press.json").c_str());
}

// The file API deletes a folder with what is in it: nothing waits in a folder that is gone.
TEST_F(Storage, AFolderDeletedOverTheFileApiTakesWhatWaitedInIt) {
  this->write("a_press.json", PRESS_RELAY_1);
  this->engine->heap = []() { return HeapRoom{LOAD_HEAP_FLOOR_BYTES - 1, SIZE_MAX}; };
  boot();
  ASSERT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"a_press.json"});
  ASSERT_EQ(remove((this->rules() + "/a_press.json").c_str()), 0);
  ASSERT_EQ(rmdir(this->rules().c_str()), 0);
  EXPECT_TRUE(this->engine->left_on_flash().empty());
  EXPECT_TRUE(this->engine->files_wait_reason().empty());
}

// A folder there but unreadable says nothing of what waits in it: the list stays as it was.
TEST_F(Storage, AFolderThatCannotBeReadKeepsWhatWaits) {
  if (geteuid() == 0)
    GTEST_SKIP() << "root reads anywhere";
  this->write("a_press.json", PRESS_RELAY_1);
  this->engine->heap = []() { return HeapRoom{LOAD_HEAP_FLOOR_BYTES - 1, SIZE_MAX}; };
  boot();
  ASSERT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"a_press.json"});
  chmod(this->rules().c_str(), 0000);
  EXPECT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"a_press.json"});
  EXPECT_FALSE(this->engine->files_wait_reason().empty());
  chmod(this->rules().c_str(), 0755);
}

// A reset removes every rule, those the boot left on flash too: they would come back at the next boot.
TEST_F(Storage, AResetRemovesTheRulesLeftOnFlashToo) {
  this->write("a_press.json", PRESS_RELAY_1);
  this->write("b_click.json", R"({"id":2,"name":"B click","triggers":[{"source":"startup"}],"actions":[]})");
  // The first file's two checks pass; the second's first finds the heap short.
  int checks = 0;
  this->engine->heap = [&]() {
    checks++;
    return checks == 3 ? HeapRoom{LOAD_HEAP_FLOOR_BYTES, SIZE_MAX} : HeapRoom{SIZE_MAX, SIZE_MAX};
  };
  boot();
  ASSERT_EQ(this->names(), std::vector<std::string>{"Input press"});
  ASSERT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"b_click.json"});

  this->engine->reset_all();
  EXPECT_TRUE(this->files().empty());
  EXPECT_TRUE(this->engine->left_on_flash().empty());
  EXPECT_GT(this->engine->add_automation(this->rule(PRESS_RELAY_1)), 0u);
}

// The boot holds a batch of file names at a time, not the whole folder, and reads on past a batch
// in name order: rules sorted after hundreds of files the loader refuses still load.
TEST_F(Storage, TheBootReadsTheFolderABatchAtATime) {
  for (unsigned i = 0; i < 300; i++) {
    char name[16];
    snprintf(name, sizeof(name), "a%03u.json", i);
    this->write(name, "");
  }
  this->write("z_b.json", R"({"id":2,"name":"Z b","triggers":[{"source":"startup"}],"actions":[]})");
  this->write("z_a.json", R"({"id":1,"name":"Z a","triggers":[{"source":"startup"}],"actions":[]})");
  boot();
  EXPECT_EQ(this->names(), (std::vector<std::string>{"Z a", "Z b"}));
  EXPECT_EQ(log().count(log().warnings, "Invalid file size"), 300u);
}

// The files left on flash count toward the rule limit, as the rules loaded do: past it the boot
// reads no further.
TEST_F(Storage, TheFilesLeftOnFlashCountTowardTheLimit) {
  static constexpr unsigned RULE_LIMIT = 255;
  for (unsigned i = 0; i <= RULE_LIMIT; i++) {
    char name[16];
    snprintf(name, sizeof(name), "r%03u.json", i);
    this->write(name, PRESS_RELAY_1);
  }
  this->engine->heap = []() { return HeapRoom{LOAD_HEAP_FLOOR_BYTES - 1, SIZE_MAX}; };
  boot();
  EXPECT_EQ(this->engine->left_on_flash().size(), RULE_LIMIT);
  EXPECT_TRUE(log().has(log().errors, "ignoring 'r255.json'"));
}

// The boot's 40 KiB block, which holds the largest file it reads: short of it, a file is left on
// flash however much is free.
TEST_F(Storage, AFileNoBlockCanHoldIsLeftOnFlash) {
  this->write("a_press.json", PRESS_RELAY_1);
  this->engine->heap = []() { return HeapRoom{SIZE_MAX, LOAD_HEAP_FLOOR_BLOCK - 1}; };
  boot();
  EXPECT_EQ(this->engine->configs().size(), 0u);
  EXPECT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"a_press.json"});
  EXPECT_EQ(this->read("a_press.json"), PRESS_RELAY_1);
  // The log has the figures the check refused it on (#452).
  EXPECT_TRUE(log().has(
      log().warnings,
      ("'a_press.json' left on flash: not enough free memory (" + std::to_string(static_cast<unsigned>(SIZE_MAX)) +
       " bytes free, " + std::to_string(LOAD_HEAP_FLOOR_BYTES) + " needed; largest block " +
       std::to_string(LOAD_HEAP_FLOOR_BLOCK - 1) + ", " + std::to_string(LOAD_HEAP_FLOOR_BLOCK) + " needed)")
          .c_str()));
}

// A CappedAllocator that counts the blocks it has handed out and not had back: a parse still
// holding its memory has some.
struct HeldAllocator : CappedAllocator {
  using CappedAllocator::CappedAllocator;
  void *allocate(size_t size) override { return this->hold(CappedAllocator::allocate(size)); }
  void deallocate(void *ptr) override {
    this->blocks.erase(ptr);
    CappedAllocator::deallocate(ptr);
  }
  void *reallocate(void *ptr, size_t size) override {
    void *moved = CappedAllocator::reallocate(ptr, size);
    if (moved != nullptr)
      this->blocks.erase(ptr);
    return this->hold(moved);
  }
  void *hold(void *ptr) {
    if (ptr != nullptr)
      this->blocks.insert(ptr);
    return ptr;
  }
  std::set<void *> blocks;
};

// A parse the heap runs out on after the floor's check passed leaves its file on flash, logged with
// the heap as it ran out, before the parse gave its memory back, and no floor's need; the file after
// it is held back with the plain line.
TEST_F(Storage, AParseThatRunsOutIsLeftOnFlashWithTheHeapItRanOutOn) {
  this->write("a_press.json", PRESS_RELAY_1);
  this->write("b_press.json", PRESS_RELAY_1);
  HeldAllocator capped(64);
  this->engine->doc_allocator = &capped;
  // A byte less free for each block the parse holds, so the figures tell when the heap was read.
  const HeapRoom room{LOAD_HEAP_FLOOR_BYTES + 5000, LOAD_HEAP_FLOOR_BLOCK + 7};
  size_t held = 0;
  this->engine->heap = [&]() {
    held = capped.blocks.size();
    return HeapRoom{room.free - held, room.largest_block};
  };
  boot();
  this->engine->doc_allocator = nullptr;
  this->engine->heap = nullptr;
  EXPECT_EQ(this->engine->configs().size(), 0u);
  EXPECT_EQ(this->engine->left_on_flash(), (std::vector<std::string>{"a_press.json", "b_press.json"}));
  EXPECT_EQ(this->read("a_press.json"), PRESS_RELAY_1);
  // The last read of the heap was the one at the failure, while the parse still held some of it.
  ASSERT_GT(held, 0u);
  EXPECT_TRUE(log().has(log().warnings, ("'a_press.json' left on flash: not enough free memory to read it (" +
                                         std::to_string(room.free - held) + " bytes free; largest block " +
                                         std::to_string(room.largest_block) + ")")
                                            .c_str()));
  EXPECT_TRUE(log().has(log().warnings, "'b_press.json' left on flash: not enough free memory"));
  EXPECT_FALSE(log().has(log().warnings, "'b_press.json' left on flash: not enough free memory ("));
}

// What the heap looks like at boot on the bench with no rules, as the engine reads it: enough for
// the floor and a few dozen small rules, in blocks of up to 108 KiB.
static constexpr size_t BENCH_BOOT_FREE = 168460;
static constexpr size_t BENCH_BOOT_BLOCK = 110592;
// The engine's ceiling on a rule file, which a save also keeps to.
static constexpr size_t RULE_FILE_BYTES = 16384;

// A file the loader refuses whole by its size is not read, so it costs the heap nothing: it holds
// back none of the files after it, and it stays as it is for its author.
TEST_F(Storage, AnOversizedFileHoldsBackNoOtherRule) {
  // A backup or an export copied into the folder: larger than any block the heap has.
  const std::string big(BENCH_BOOT_BLOCK + 4000, ' ');
  this->write("a_backup.json", big);
  this->write("b_press.json", PRESS_RELAY_1);
  this->engine->heap = []() { return HeapRoom{BENCH_BOOT_FREE, BENCH_BOOT_BLOCK}; };
  boot();
  EXPECT_TRUE(this->built("Input press"));
  EXPECT_TRUE(this->engine->left_on_flash().empty());
  EXPECT_EQ(this->read("a_backup.json"), big);
  EXPECT_TRUE(log().has(log().warnings, "Invalid file size"));
}

// A file refused by its size, empty or over the ceiling, holds no rule: past the floor it is refused
// as it is before it, and holds no add back.
TEST_F(Storage, AFileRefusedByItsSizeIsNoRuleLeftOnFlash) {
  const std::string big(RULE_FILE_BYTES + 1, ' ');
  this->write("a_press.json", PRESS_RELAY_1);
  this->write("b_blank.json", "");
  this->write("c_backup.json", big);
  this->engine->heap = []() { return HeapRoom{LOAD_HEAP_FLOOR_BYTES - 1, SIZE_MAX}; };
  boot();
  EXPECT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"a_press.json"});
  EXPECT_EQ(log().count(log().warnings, "Invalid file size"), 2u);
  EXPECT_EQ(this->read("b_blank.json"), "");
  EXPECT_EQ(this->read("c_backup.json"), big);
}

// A string longer than its key takes is the loader's to refuse, as a word it does not know: the log
// names the file and why, the file stays as it is, and it is no rule left on flash (#466).
TEST_F(Storage, AStringPastItsLongestIsRefusedAtBoot) {
  const std::string text = R"({"id":1,"name":"Long","triggers":[{"source":"input","type":"press","object_id":")" +
                           std::string(OBJECT_ID_MAX_BYTES + 1, 'a') + R"("}],"actions":[]})";
  this->write("a_long.json", text);
  this->write("b_press.json", PRESS_RELAY_1);
  boot();
  EXPECT_EQ(this->names(), std::vector<std::string>{"Input press"});
  EXPECT_TRUE(this->built("Input press"));
  EXPECT_TRUE(this->engine->not_loaded().empty());
  EXPECT_EQ(this->read("a_long.json"), text);
  EXPECT_TRUE(log().has(log().errors, "a_long.json: \"object_id\" is longer than 127 bytes"));
}

// --- The rule limits (#450) ---

// A rule with these many triggers, actions, else actions and members of an `and`, each list left
// out when empty.
static std::string limits_rule(const std::string &name, size_t triggers, size_t actions, size_t else_actions,
                               size_t members = 0) {
  auto list = [](const char *item, size_t count) {
    std::string out = "[";
    for (size_t i = 0; i < count; i++)
      out += std::string(i > 0 ? "," : "") + item;
    return out + "]";
  };
  std::string json = R"({"name":")" + name + R"(","triggers":)" + list(R"({"source":"startup"})", triggers);
  if (members > 0)
    json +=
        R"(,"condition":{"type":"and","conditions":)" + list(R"({"type":"input","object_id":"in_1"})", members) + "}";
  json += R"(,"actions":)" + list(R"({"source":"delay","delay_ms":1000})", actions);
  if (else_actions > 0)
    json += R"(,"else_actions":)" + list(R"({"source":"delay","delay_ms":1000})", else_actions);
  return json + "}";
}

// A config built in a lambda meets the limits a document does: past one, an add and an update are
// refused with the reason before anything else is weighed, nothing written and the rule left as it
// was; at them it is stored (#463).
TEST_F(Storage, TheApiRefusesARulePastTheLimits) {
  boot();
  const AutomationConfig small =
      this->rule(R"({"name":"Many","triggers":[{"source":"startup"}],"condition":{"type":"and","conditions":[)"
                 R"({"type":"input","object_id":"in_1"}]},"actions":[{"source":"delay","delay_ms":1}],)"
                 R"("else_actions":[{"source":"delay","delay_ms":1}]})");
  const ConditionConfig leaf = small.condition.sub_conditions.front();
  // A group of two groups, `first` and `second` members in them: 1 + (1 + first) + (1 + second).
  auto groups = [&leaf](size_t first, size_t second) {
    ConditionConfig top = ConditionConfig();
    top.type = ConditionType::AND;
    for (size_t members : {first, second}) {
      ConditionConfig group;
      group.type = ConditionType::OR;
      group.sub_conditions.assign(members, leaf);
      top.sub_conditions.push_back(group);
    }
    return top;
  };
  struct Case {
    std::function<void(AutomationConfig &)> grow;
    const char *reason;
  };
  const std::vector<Case> cases = {
      {[](AutomationConfig &c) { c.triggers.assign(MAX_TRIGGERS + 1, c.triggers.front()); }, "More than 64 triggers"},
      {[](AutomationConfig &c) { c.actions.assign(MAX_ACTIONS + 1, c.actions.front()); }, "More than 128 actions"},
      {[](AutomationConfig &c) { c.else_actions.assign(MAX_ACTIONS + 1, c.else_actions.front()); },
       "More than 128 else actions"},
      {[&groups](AutomationConfig &c) { c.condition = groups(32, 30); }, "More than 64 conditions"},
  };
  // No room to save and a name too long either: the limit is the reason given.
  const std::string long_name(NAME_MAX_LENGTH + 1, 'x');
  this->engine->heap = []() { return HeapRoom{0, 0}; };
  for (const Case &c : cases) {
    AutomationConfig past = small;
    c.grow(past);
    past.name = long_name;
    std::string error;
    EXPECT_EQ(this->engine->add_automation(std::move(past), &error), 0u) << c.reason;
    EXPECT_EQ(error, c.reason);
  }
  EXPECT_TRUE(this->files().empty());
  this->engine->heap = nullptr;

  AutomationConfig at_limits = small;
  at_limits.triggers.assign(MAX_TRIGGERS, small.triggers.front());
  at_limits.actions.assign(MAX_ACTIONS, small.actions.front());
  at_limits.else_actions.assign(MAX_ACTIONS, small.else_actions.front());
  at_limits.condition = groups(32, 29);
  AutomationConfig reshaped = at_limits;
  reshaped.condition = groups(29, 32);
  std::string error;
  const uint32_t id = this->engine->add_automation(std::move(at_limits), &error);
  ASSERT_GT(id, 0u) << error;
  const std::string written = this->read("many.json");

  this->engine->heap = []() { return HeapRoom{0, 0}; };
  for (const Case &c : cases) {
    AutomationConfig past = small;
    c.grow(past);
    past.name = long_name;
    error.clear();
    EXPECT_FALSE(this->engine->update_automation(id, std::move(past), &error)) << c.reason;
    EXPECT_EQ(error, c.reason);
  }
  EXPECT_EQ(this->config("Many")->triggers.size(), MAX_TRIGGERS);
  EXPECT_EQ(this->read("many.json"), written);

  // At every limit an update is taken, the file written again.
  this->engine->heap = nullptr;
  error.clear();
  EXPECT_TRUE(this->engine->update_automation(id, std::move(reshaped), &error)) << error;
  EXPECT_NE(this->read("many.json"), written);
  EXPECT_EQ(this->config("Many")->condition.sub_conditions.front().sub_conditions.size(), 29u);
}

// A config whose condition groups nest deeper than a file reads back is refused by the API with a
// reason of its own, an add and an update alike, nothing written; one at the depth is stored and
// loads at the next boot (#472).
TEST_F(Storage, TheApiRefusesGroupsDeeperThanAFileReadsBack) {
  boot();
  const AutomationConfig base =
      this->rule(R"({"name":"Deep","triggers":[{"source":"startup"}],"condition":{"type":"input","object_id":"in_1"},)"
                 R"("actions":[{"source":"delay","delay_ms":1}]})");
  auto nested = [&base](size_t depth) {
    AutomationConfig config = base;
    for (size_t i = 0; i < depth; i++) {
      ConditionConfig group;
      group.type = ConditionType::OR;
      group.sub_conditions.push_back(std::move(config.condition));
      config.condition = std::move(group);
    }
    return config;
  };
  std::string error;
  EXPECT_EQ(this->engine->add_automation(nested(MAX_GROUP_DEPTH + 1), &error), 0u);
  EXPECT_EQ(error, "Conditions nested more than 4 groups deep");
  EXPECT_TRUE(this->files().empty());

  const uint32_t id = this->engine->add_automation(nested(MAX_GROUP_DEPTH), &error);
  ASSERT_GT(id, 0u) << error;
  const std::string written = this->read("deep.json");
  error.clear();
  EXPECT_FALSE(this->engine->update_automation(id, nested(MAX_GROUP_DEPTH + 1), &error));
  EXPECT_EQ(error, "Conditions nested more than 4 groups deep");
  EXPECT_EQ(this->read("deep.json"), written);
  EXPECT_TRUE(this->built("Deep"));
  ASSERT_NE(this->config("Deep"), nullptr);
  EXPECT_EQ(RuleCounts::of(*this->config("Deep")).group_depth, MAX_GROUP_DEPTH);

  reboot();
  EXPECT_EQ(this->names(), std::vector<std::string>{"Deep"});
  EXPECT_TRUE(this->built("Deep"));
  ASSERT_NE(this->config("Deep"), nullptr);
  EXPECT_EQ(RuleCounts::of(*this->config("Deep")).group_depth, MAX_GROUP_DEPTH);
}

// A rule at every limit loads on a heap with room for what it keeps: what its file's text and parse
// take goes before the services start.
TEST_F(Storage, ARuleAtTheLimitsLoads) {
  const std::string rule = limits_rule("At the limits", MAX_TRIGGERS, MAX_ACTIONS, MAX_ACTIONS, MAX_CONDITIONS - 1);
  ASSERT_LE(rule.size(), RULE_FILE_BYTES);
  this->write("at_the_limits.json", rule);
  this->engine->heap = []() { return HeapRoom{BENCH_BOOT_FREE, BENCH_BOOT_BLOCK}; };
  boot();
  EXPECT_TRUE(this->built("At the limits"));
  EXPECT_TRUE(this->engine->not_loaded().empty());
}

// A rule past the limits, one an older firmware saved, stays on flash as it is: the log names the
// limit, dump_config counts it apart from those left for lack of memory, and the list of files not
// loaded names it with them. No heap loads it, so it holds back none of the files after it.
TEST_F(Storage, TheBootLeavesARulePastTheLimitsOnFlashAndCountsIt) {
  const std::string triggers = limits_rule("Triggers", MAX_TRIGGERS + 1, 1, 0);
  // What a save took before the limits: 430 steps in one 16 KiB file.
  const std::string steps = limits_rule("Steps", 1, 430, 0);
  ASSERT_LE(steps.size(), RULE_FILE_BYTES);
  static const char *const LATER =
      R"({"id":4,"name":"Later","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})";
  this->write("a_triggers.json", triggers);
  this->write("b_press.json", PRESS_RELAY_1);
  this->write("c_steps.json", steps);
  this->write("d_later.json", LATER);
  // Room for the first three files: before each, and after the one that loads. The fourth is left
  // for lack of memory.
  int checks = 0;
  this->engine->heap = [&checks]() {
    return ++checks <= 4 ? HeapRoom{SIZE_MAX, SIZE_MAX} : HeapRoom{LOAD_HEAP_FLOOR_BYTES - 1, SIZE_MAX};
  };
  boot();
  EXPECT_TRUE(this->built("Input press"));
  EXPECT_EQ(this->engine->past_limits(), (std::vector<std::string>{"a_triggers.json", "c_steps.json"}));
  EXPECT_EQ(this->engine->left_on_flash(), std::vector<std::string>{"d_later.json"});
  EXPECT_EQ(this->engine->not_loaded(), (std::vector<std::string>{"a_triggers.json", "c_steps.json", "d_later.json"}));
  EXPECT_EQ(this->read("a_triggers.json"), triggers);
  EXPECT_EQ(this->read("c_steps.json"), steps);
  EXPECT_TRUE(log().has(log().warnings, "a_triggers.json left on flash: More than 64 triggers"));
  EXPECT_TRUE(log().has(log().warnings, "c_steps.json left on flash: More than 128 actions"));
  // Only the file left for lack of memory holds an add back.
  EXPECT_EQ(this->engine->files_wait_reason(),
            "1 saved rule was not loaded for lack of memory; delete it, or make room and restart, before adding or "
            "renaming a rule");
  this->engine->heap = nullptr;
  this->engine->dump_config();
  EXPECT_TRUE(log().has(log().lines, "Left on flash for lack of memory: 1"));
  EXPECT_TRUE(log().has(log().lines, "Left on flash past the rule limits: 2"));

  // They are rules too: a reset removes them with the rest.
  this->engine->reset_all();
  EXPECT_TRUE(this->files().empty());
  EXPECT_TRUE(this->engine->not_loaded().empty());
}

// A file past the limits holds back no add and no rename, and no move of a rule to its own file:
// the next boot leaves it on flash wherever the others go. Dropped over the file API, it is no
// longer counted.
TEST_F(Storage, ARulePastTheLimitsHoldsNothingBack) {
  this->write("a_steps.json", limits_rule("Steps", 1, 0, MAX_ACTIONS + 1));
  this->write("b_press.json", PRESS_RELAY_1);
  boot();
  EXPECT_EQ(this->engine->past_limits(), std::vector<std::string>{"a_steps.json"});
  EXPECT_TRUE(this->engine->files_wait_reason().empty());
  EXPECT_EQ(this->files(), (std::vector<std::string>{"a_steps.json", "input_press.json"}));
  std::string error;
  EXPECT_GT(this->engine->add_automation(this->rule(R"({"name":"New","triggers":[{"source":"startup"}]})"), &error), 0u)
      << error;
  AutomationConfig renamed = this->rule(PRESS_RELAY_1);
  renamed.name = "Renamed";
  EXPECT_TRUE(this->engine->update_automation(this->id_of("Input press"), std::move(renamed), &error)) << error;

  ASSERT_EQ(remove((this->rules() + "/a_steps.json").c_str()), 0);
  EXPECT_TRUE(this->engine->past_limits().empty());
  EXPECT_TRUE(this->engine->not_loaded().empty());
}

// They count as the rules loaded do: among the 255 files the boot takes, and among the 32 an add
// stops at, as one cut down to the limits loads at the next boot.
TEST_F(Storage, TheRulesPastTheLimitsCountTowardBothRuleLimits) {
  static constexpr unsigned RULE_LIMIT = 255;
  const std::string past = limits_rule("Past", MAX_TRIGGERS + 1, 0, 0);
  for (unsigned i = 0; i <= RULE_LIMIT; i++) {
    char name[16];
    snprintf(name, sizeof(name), "r%03u.json", i);
    this->write(name, past);
  }
  boot();
  EXPECT_EQ(this->engine->past_limits().size(), RULE_LIMIT);
  EXPECT_TRUE(log().has(log().errors, "ignoring 'r255.json'"));
  auto drop = [this](unsigned from, unsigned to) {
    for (unsigned i = from; i < to; i++) {
      char name[16];
      snprintf(name, sizeof(name), "r%03u.json", i);
      ASSERT_EQ(remove((this->rules() + "/" + name).c_str()), 0);
    }
  };
  drop(0, RULE_LIMIT - MAX_RULES_TO_ADD);
  std::string error;
  EXPECT_EQ(this->engine->add_automation(this->rule(R"({"name":"New","triggers":[{"source":"startup"}]})"), &error),
            0u);
  EXPECT_EQ(error, TOO_MANY_RULES);
  drop(RULE_LIMIT - MAX_RULES_TO_ADD, RULE_LIMIT - MAX_RULES_TO_ADD + 1);
  EXPECT_GT(this->engine->add_automation(this->rule(R"({"name":"New","triggers":[{"source":"startup"}]})"), &error), 0u)
      << error;
}

// The limit is on the two together: neither the rules loaded nor the files past the limits make 32
// here, and the add is refused until one of them goes.
TEST_F(Storage, LoadedRulesAndThosePastTheLimitsReachTheAddLimitTogether) {
  for (unsigned i = 1; i < MAX_RULES_TO_ADD; i++)
    this->write(("rule_" + std::to_string(i) + ".json").c_str(), numbered_rule(i));
  this->write("past.json", limits_rule("Past", MAX_TRIGGERS + 1, 0, 0));
  boot();
  ASSERT_EQ(this->engine->configs().size(), MAX_RULES_TO_ADD - 1);
  ASSERT_EQ(this->engine->past_limits().size(), 1u);
  std::string error;
  EXPECT_EQ(this->engine->add_automation(this->rule(numbered_rule(50).c_str()), &error), 0u);
  EXPECT_EQ(error, TOO_MANY_RULES);
  ASSERT_TRUE(this->engine->remove_automation(this->id_of("Rule 1")));
  EXPECT_GT(this->engine->add_automation(this->rule(numbered_rule(50).c_str()), &error), 0u) << error;
}

// A save needs a block that holds the lists its build takes together, each reserved at its size:
// one that holds only the longest leaves the next to a heap that may have no room left for it, and
// new would abort however much is free. An update that does not grow the rule needs it too, as it is
// built beside the rule it replaces.
TEST_F(Storage, ASaveNeedsABlockForItsLists) {
  boot();
  size_t largest = SIZE_MAX;
  this->engine->heap = [&largest]() { return HeapRoom{SIZE_MAX, largest}; };
  struct Case {
    std::string json;
    size_t block;
  };
  const std::vector<Case> cases = {
      {limits_rule("Triggers", 10, 0, 0), 10 * sizeof(CompiledTrigger)},
      // Both branches and the trigger.
      {limits_rule("Branches", 1, 3, 12), sizeof(CompiledTrigger) + 15 * sizeof(CompiledAction)},
      // A group inside a group: the members of both.
      {R"({"name":"Groups","triggers":[{"source":"startup"}],"condition":{"type":"and","conditions":[)"
       R"({"type":"input","object_id":"in_1"},{"type":"or","conditions":[)" +
           std::string(R"({"type":"input","object_id":"in_1"},)") + R"({"type":"input","object_id":"in_1"},)" +
           R"({"type":"input","object_id":"in_1"},{"type":"input","object_id":"in_1"},)" +
           R"({"type":"input","object_id":"in_1"},{"type":"input","object_id":"in_1"}]}]}})",
       sizeof(CompiledTrigger) + 8 * sizeof(CompiledCondition)},
  };
  for (const Case &c : cases) {
    const AutomationConfig config = this->rule(c.json.c_str());
    ASSERT_GT(c.block, config.name.size() + 1);
    ASSERT_GT(c.block, sizeof(CompiledTrigger));
    largest = c.block - 1;
    std::string error;
    EXPECT_EQ(this->engine->add_automation(AutomationConfig(config), &error), 0u) << config.name;
    EXPECT_EQ(error, NO_MEMORY_TO_SAVE) << config.name;
    largest = c.block;
    EXPECT_GT(this->engine->add_automation(AutomationConfig(config), &error), 0u) << error;
  }
  EXPECT_EQ(this->files(), (std::vector<std::string>{"branches.json", "groups.json", "triggers.json"}));

  AutomationConfig off = this->rule(limits_rule("Triggers", 10, 0, 0).c_str());
  off.enabled = false;
  largest = 10 * sizeof(CompiledTrigger) - 1;
  std::string error;
  EXPECT_FALSE(this->engine->update_automation(this->id_of("Triggers"), AutomationConfig(off), &error));
  EXPECT_EQ(error, NO_MEMORY_TO_SAVE);
  EXPECT_TRUE(this->config("Triggers")->enabled);
  largest = 10 * sizeof(CompiledTrigger);
  EXPECT_TRUE(this->engine->update_automation(this->id_of("Triggers"), std::move(off), &error)) << error;
}

// The rules are built after every file is read: the floor is kept above what the ones loaded so far
// will take, so the services find it when the builds are done.
TEST_F(Storage, TheFloorCountsTheBuildsStillToCome) {
  std::vector<std::string> texts;
  for (int i = 1; i <= 4; i++) {
    texts.push_back(R"({"id":)" + std::to_string(i) + R"(,"name":"Rule )" + std::to_string(i) +
                    R"(","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})");
    this->write("r" + std::to_string(i) + ".json", texts.back());
  }
  AutomationConfig one = this->rule(
      R"({"name":"Rule 1","triggers":[{"source":"startup"}],"actions":[{"source":"delay","delay_ms":1000}]})");
  one.file = "r1.json";
  const size_t built = one.heap_bytes();
  // Room for two rules' builds above the floor, not three.
  this->engine->heap = [built]() { return HeapRoom{LOAD_HEAP_FLOOR_BYTES + 2 * built + built / 2, SIZE_MAX}; };
  boot();
  EXPECT_EQ(this->names(), (std::vector<std::string>{"Rule 1", "Rule 2"}));
  EXPECT_EQ(this->engine->left_on_flash(), (std::vector<std::string>{"r3.json", "r4.json"}));
  // The third was read and let go once its build did not fit: its file is as it was, as the fourth's.
  EXPECT_EQ(this->read("r3.json"), texts[2]);
  EXPECT_EQ(this->read("r4.json"), texts[3]);
  // The third is logged with the figures its check read and the builds it needed room for; the
  // fourth, left after it, without (#452).
  EXPECT_TRUE(
      log().has(log().warnings, ("'r3.json' left on flash: not enough free memory (" +
                                 std::to_string(LOAD_HEAP_FLOOR_BYTES + 2 * built + built / 2) + " bytes free, " +
                                 std::to_string(LOAD_HEAP_FLOOR_BYTES + 3 * built) + " needed; ")
                                    .c_str()));
  EXPECT_TRUE(log().has(log().warnings, "'r4.json' left on flash: not enough free memory"));
  EXPECT_FALSE(log().has(log().warnings, "'r4.json' left on flash: not enough free memory ("));
}

// A parse the heap cannot take is refused with the figures in the log (#452).
TEST_F(Storage, AParseTheHeapCannotTakeSaysHowShortItIs) {
  boot();
  JsonDocument doc;
  // A cron trigger's fields make the parse's need larger than the lists' block, so each figure shows.
  ASSERT_EQ(deserializeJson(doc, CRON_STEP), DeserializationError::Ok);
  const RuleCounts counts = RuleCounts::of(doc.as<JsonObjectConst>());
  ASSERT_GT(counts.parse_bytes(), counts.lists_bytes());
  size_t free = counts.parse_bytes() - 1;
  size_t largest = SIZE_MAX;
  this->engine->heap = [&free, &largest]() { return HeapRoom{free, largest}; };
  log().clear();
  EXPECT_FALSE(this->engine->has_block_to_parse(counts));
  EXPECT_EQ(log().warnings.size(), 1u);
  EXPECT_TRUE(log().errors.empty());
  EXPECT_TRUE(log().has(log().warnings, ("Not enough free memory to read a rule (" + std::to_string(free) +
                                         " bytes free, " + std::to_string(counts.parse_bytes()) + " needed; ")
                                            .c_str()));
  free++;
  EXPECT_TRUE(this->engine->has_block_to_parse(counts));
  // And a byte short of the block its lists take, whatever the total.
  largest = counts.lists_bytes() - 1;
  EXPECT_FALSE(this->engine->has_block_to_parse(counts));
  EXPECT_TRUE(log().has(
      log().warnings,
      ("largest block " + std::to_string(largest) + ", " + std::to_string(counts.lists_bytes()) + " needed)").c_str()));
  largest++;
  EXPECT_TRUE(this->engine->has_block_to_parse(counts));
}

// The floors are kept on what heap_bytes counts: each part a rule holds on the heap adds to it.
TEST_F(Storage, HeapBytesCountsEveryPartOfARule) {
  const size_t base = this->rule(R"({"name":"Base","triggers":[{"source":"startup"}],"actions":[]})").heap_bytes();
  EXPECT_GE(base, sizeof(AutomationConfig) + sizeof(TriggerConfig));
  const std::string named = R"({"name":")" + std::string(40, 'n') + R"(","triggers":[{"source":"startup"}]})";
  EXPECT_GE(this->rule(named.c_str()).heap_bytes(), base + 40);
  EXPECT_GE(this->rule(R"({"name":"Base","triggers":[{"source":"cron","cron":"*/2 * * * * *","cron_preset":"custom"}],
                           "actions":[]})")
                .heap_bytes(),
            base + 30);
  EXPECT_GE(this->rule(R"({"name":"Base","triggers":[{"source":"startup"}],"condition":{"type":"and","conditions":[
                           {"type":"input","object_id":"in_1"},{"type":"input","object_id":"in_2"}]},"actions":[]})")
                .heap_bytes(),
            base + 2 * sizeof(ConditionConfig));
  EXPECT_GE(this->rule(R"({"name":"Base","triggers":[{"source":"startup"}],"actions":[],
                           "else_actions":[{"source":"delay","delay_ms":1000}]})")
                .heap_bytes(),
            base + sizeof(ActionConfig));
  EXPECT_GE(this->rule(R"({"name":"Base","triggers":[{"source":"startup"}],"actions":[
                           {"source":"climate","type":"set_preset","climate":"living-room","preset":"eco"}]})")
                .heap_bytes(),
            base + sizeof(ActionConfig) + CLIMATE_ACTION_BYTES);
}

}  // namespace esphome::automations::testing
