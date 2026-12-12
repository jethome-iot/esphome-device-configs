// web_device_dashboard's meter routes over the settings, the meter and its fake chip, reached
// through the harness's web_server_base stand-in exactly as a request off the socket would.

#include <ArduinoJson.h>
#include <gtest/gtest.h>
#include <functional>
#include <memory>

#include "common.h"
#include "esphome/components/web_device_dashboard/web_device_dashboard.h"

namespace esphome::meter_settings::testing {
namespace {

static const char *const GET = "/api/device/meter";
static const char *const SAVE = "/api/device/meter/save";
static const char *const RESET = "/api/device/meter/reset";

// A host build has one task, so every job runs inline; `loop_busy` refuses one the way the
// dispatcher does when the loop task never gets to it.
class TestDashboard : public web_device_dashboard::WebDeviceDashboard {
 public:
  using WebDeviceDashboard::WebDeviceDashboard;
  bool loop_busy{false};

 protected:
  bool run_on_loop_(std::function<bool()> &&job) override {
    if (this->loop_busy)
      return false;
    return WebDeviceDashboard::run_on_loop_(std::move(job));
  }
};

struct Reply {
  int code{0};
  JsonDocument json;
  JsonVariant operator[](const char *key) { return this->json[key]; }
  std::string error() { return this->json["error"] | ""; }
};

class Routes : public Settings {
 protected:
  void SetUp() override {
    Settings::SetUp();
    // web_origin_guard serves a Host only when it names this device, as device.local does (#107).
    static const bool named = (App.pre_setup("device", 6, "", 0), true);
    (void) named;
    this->dashboard = std::make_unique<TestDashboard>(&this->base);
    this->dashboard->set_meter_settings(&this->rig->settings);
    this->dashboard->setup();
  }

  Reply call(http_method method, const std::string &url, const std::string &body = "",
             const std::string &content_type = "application/json") {
    AsyncWebServerRequest request(method, url, body, content_type);
    request.set_header("Host", "device.local");
    EXPECT_TRUE(this->base.get_server()->dispatch(request));
    Reply reply;
    reply.code = request.response_code;
    EXPECT_EQ(deserializeJson(reply.json, request.response_body), DeserializationError::Ok) << request.response_body;
    return reply;
  }
  Reply get(const std::string &url = GET) { return this->call(HTTP_GET, url); }
  Reply post(const std::string &url, const std::string &body) { return this->call(HTTP_POST, url, body); }

  web_server_base::WebServerBase base;
  std::unique_ptr<TestDashboard> dashboard;
};

TEST_F(Routes, CapabilitiesSayTheRoutesAreThere) {
  this->rig->boot();
  Reply reply = this->get("/api/device/capabilities");
  EXPECT_EQ(reply.code, 200);
  EXPECT_TRUE(reply.json["meter"].as<bool>());
}

TEST_F(Routes, GetListsEveryPhaseWithATransformer) {
  write_file(R"({"version":1,"records":[{"phase":"B","turns":1500}]})");
  this->rig->boot();

  Reply reply = this->get();
  ASSERT_EQ(reply.code, 200);
  JsonArray phases = reply.json["phases"];
  ASSERT_EQ(phases.size(), 2u);  // phase C has none
  JsonObject a = phases[0];
  EXPECT_EQ(a["phase"].as<std::string>(), "A");
  EXPECT_EQ(a["turns"].as<float>(), 3000);
  EXPECT_EQ(a["phase_shift"].as<float>(), 0);
  EXPECT_EQ(a["pga"].as<std::string>(), "auto");
  EXPECT_FALSE(a["stored"].as<bool>());
  EXPECT_EQ(a["defaults"]["turns"].as<float>(), 3000);
  EXPECT_EQ(a["defaults"]["pga"].as<std::string>(), "auto");
  JsonObject b = phases[1];
  EXPECT_EQ(b["phase"].as<std::string>(), "B");
  EXPECT_EQ(b["turns"].as<float>(), 1500);
  EXPECT_FLOAT_EQ(b["phase_shift"].as<float>(), 0.05f);
  EXPECT_EQ(b["pga"].as<std::string>(), "4x");
  EXPECT_TRUE(b["stored"].as<bool>());
  EXPECT_TRUE(b["applied"].as<bool>());
  EXPECT_TRUE(a["applied"].as<bool>());
  EXPECT_EQ(b["defaults"]["turns"].as<float>(), 3000);
  EXPECT_FLOAT_EQ(b["defaults"]["phase_shift"].as<float>(), 0.05f);
  EXPECT_EQ(b["defaults"]["pga"].as<std::string>(), "4x");
  EXPECT_EQ(reply.json["limits"]["turns_max"].as<int>(), 100000);
  EXPECT_NEAR(reply.json["limits"]["phase_shift_max"].as<float>(), 2.2412f, 0.0001f);  // 255 cycles at 50 Hz
  EXPECT_TRUE(reply.json["can_save"].as<bool>());
}

TEST_F(Routes, ARecordTheChipRefusedAtBootIsStoredNotApplied) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":6000}]})");
  this->rig->boot();

  Reply reply = this->get();
  JsonObject a = reply.json["phases"][0];
  EXPECT_TRUE(a["stored"].as<bool>());
  EXPECT_FALSE(a["applied"].as<bool>());
  EXPECT_EQ(a["turns"].as<float>(), 3000);  // what the chip runs
}

TEST_F(Routes, ASaveGoesToTheChipThenToTheFile) {
  this->rig->boot();

  Reply reply = this->post(SAVE, R"({"phase":"a","turns":2000,"phase_shift":-0.1,"pga":"4X"})");
  ASSERT_EQ(reply.code, 200) << reply.error();
  JsonObject a = reply.json["phases"][0];
  EXPECT_EQ(a["turns"].as<float>(), 2000);
  EXPECT_FLOAT_EQ(a["phase_shift"].as<float>(), -0.1f);
  EXPECT_EQ(a["pga"].as<std::string>(), "4x");
  EXPECT_TRUE(a["stored"].as<bool>());
  EXPECT_EQ(this->gain(0), 32663);
  EXPECT_EQ(this->pga(0), 2);
  EXPECT_EQ(this->rig->turns_a.state, 2000);
  JsonDocument doc;
  ASSERT_EQ(deserializeJson(doc, read_file()), DeserializationError::Ok);
  EXPECT_EQ(doc["records"][0]["phase"].as<std::string>(), "A");
  EXPECT_EQ(doc["records"][0]["turns"].as<int>(), 2000);
  EXPECT_EQ(doc["records"][0]["pga"].as<std::string>(), "4x");

  // Any one field: the others stay as they are.
  reply = this->post(SAVE, R"({"phase":"A","pga":"auto"})");
  ASSERT_EQ(reply.code, 200) << reply.error();
  EXPECT_EQ(reply.json["phases"][0]["turns"].as<float>(), 2000);
  EXPECT_EQ(this->pga(0), 1);
}

TEST_F(Routes, ASettingTheChipRefusesIs400AndChangesNothing) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->boot();
  const std::string before = read_file();

  Reply reply = this->post(SAVE, R"({"phase":"A","turns":6000})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(),
            "The meter refused phase A at 6000.00 turns, phase shift 0.000, PGA auto; the device log says why");
  EXPECT_EQ(this->gain(0), 65327);
  EXPECT_EQ(read_file(), before);
  EXPECT_EQ(this->get()["phases"][0]["turns"].as<float>(), 2000);
}

TEST_F(Routes, APhaseShiftTheChipCannotDelayIs400) {
  this->rig->boot();
  this->rig->chip.clear_writes();

  Reply reply = this->post(SAVE, R"({"phase":"A","phase_shift":3.0})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(),
            "The meter refused phase A at 3000.00 turns, phase shift 3.000, PGA auto; the device log says why");
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_FALSE(file_exists());
}

TEST_F(Routes, AWriteTheChipDoesNotReadBackIs500AndChangesNothing) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->boot();
  const std::string before = read_file();
  this->rig->chip.stick(atm90e32::ATM90E32_REGISTER_IGAINA);  // holds 2000 turns' gain

  // A reset: the YAML gain does not read back, so the record and the chip stay at 2000 turns.
  Reply reply = this->post(RESET, R"({"phase":"A"})");
  EXPECT_EQ(reply.code, 500);
  EXPECT_EQ(reply.error(), "The meter did not take phase A's setting; the device log says why");
  EXPECT_EQ(read_file(), before);
  Reply list = this->get();
  JsonObject a = list["phases"][0];
  EXPECT_TRUE(a["stored"].as<bool>());
  EXPECT_EQ(a["turns"].as<float>(), 2000);
  EXPECT_EQ(this->gain(0), 65327);

  // A save the same way: 4X at 2000 turns is gain 32663.
  reply = this->post(SAVE, R"({"phase":"A","pga":"4x"})");
  EXPECT_EQ(reply.code, 500);
  EXPECT_EQ(read_file(), before);
  EXPECT_EQ(this->get()["phases"][0]["turns"].as<float>(), 2000);
}

TEST_F(Routes, AFileThatIsNotWrittenIs500WithTheChipOnTheChange) {
  write_file(R"({"version":1,"records":[{"phase":"B","turns":1500}]})");
  this->rig->boot();
  const std::string before = read_file();
  this->rig->settings.writes = {false, false};

  Reply reply = this->post(SAVE, R"({"phase":"A","turns":2000})");
  EXPECT_EQ(reply.code, 500);
  EXPECT_EQ(reply.error(), "meter.json was not written; the change runs until the next reboot");
  EXPECT_EQ(this->gain(0), 65327);
  reply = this->post(RESET, R"({"phase":"B"})");
  EXPECT_EQ(reply.code, 500);
  EXPECT_EQ(reply.error(), "meter.json was not written; the change runs until the next reboot");
  EXPECT_EQ(this->gain(1), 48995);
  EXPECT_EQ(read_file(), before);
  Reply list = this->get();
  EXPECT_EQ(list.json["phases"][0]["turns"].as<float>(), 2000);
  EXPECT_FALSE(list.json["phases"][1]["stored"].as<bool>());
}

TEST_F(Routes, WithoutMeterSettingsTheRoutesAreNotFound) {
  this->rig->boot();
  this->dashboard->set_meter_settings(nullptr);
  EXPECT_TRUE(this->get("/api/device/capabilities").json["meter"].isNull());
  for (Reply reply :
       {this->get(), this->post(SAVE, R"({"phase":"A","turns":2000})"), this->post(RESET, R"({"phase":"A"})")}) {
    EXPECT_EQ(reply.code, 404);
    EXPECT_EQ(reply.error(), "No meter settings");
  }
}

TEST_F(Routes, ASettingThatCannotBePutBackIsLogged) {
  this->rig->boot();
  // Neither the new gain nor the old one reads back.
  this->rig->chip.stick(atm90e32::ATM90E32_REGISTER_IGAINA);
  this->rig->chip.set(atm90e32::ATM90E32_REGISTER_IGAINA, 1);

  Reply reply = this->post(SAVE, R"({"phase":"A","turns":2000})");
  EXPECT_EQ(reply.code, 500);
  EXPECT_TRUE(log().has_error("Phase A: the previous transformer setting did not go back either"));
  EXPECT_EQ(read_file().find("2000"), std::string::npos);
}

TEST_F(Routes, AMeterThatFailedSetupIs500) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->meter.set_host_target(nullptr);  // the chip does not answer
  this->rig->boot();
  const std::string before = read_file();

  for (const char *url : {SAVE, RESET}) {
    Reply reply = this->post(url, R"({"phase":"A","turns":1000})");
    EXPECT_EQ(reply.code, 500) << url;
    EXPECT_EQ(reply.error(), "The meter failed its setup; nothing was written") << url;
  }
  EXPECT_EQ(read_file(), before);
}

TEST_F(Routes, AFileThatDidNotLoadIs503UntilFixed) {
  write_file("{oops");
  this->rig->boot();
  this->rig->chip.clear_writes();

  EXPECT_FALSE(this->get()["can_save"].as<bool>());
  for (const char *url : {SAVE, RESET}) {
    Reply reply = this->post(url, R"({"phase":"A","turns":2000})");
    EXPECT_EQ(reply.code, 503) << url;
    EXPECT_EQ(reply.error(), "meter.json did not load whole; fix it and reboot") << url;
  }
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_EQ(read_file(), "{oops");
}

TEST_F(Routes, TheEntitySettingsDoNotHoldMeterJson) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000}]})");
  this->rig->boot();

  Reply caps = this->get("/api/device/capabilities");
  for (JsonVariant type : caps.json["entity_settings"]["types"].as<JsonArray>())
    EXPECT_NE(type.as<std::string>(), "meter");
  Reply reply = this->get("/api/device/entity-settings?type=meter");
  EXPECT_EQ(reply.code, 404);
  EXPECT_EQ(reply.error(), "Settings type not found");
  reply = this->get("/api/device/entity-settings-meta");
  EXPECT_TRUE(reply.json["settings"]["meter"].isNull());
}

TEST_F(Routes, ABodyThatIsNotAChangeIs400) {
  this->rig->boot();
  this->rig->chip.clear_writes();

  for (const auto &[body, error] : std::vector<std::pair<const char *, const char *>>{
           {"not json", "Invalid JSON"},
           {R"([1])", "Invalid JSON"},
           {R"({"turns":2000})", "'phase' must be A, B or C"},
           {R"({"phase":"D","turns":2000})", "'phase' must be A, B or C"},
           {R"({"phase":1,"turns":2000})", "'phase' must be A, B or C"},
           {R"({"phase":"AB","turns":2000})", "'phase' must be A, B or C"},
           {R"({"phase":"C","turns":2000})", "Phase C has no current transformer"},
           {R"({"phase":"A"})", "Nothing to change: give turns, phase_shift or pga"},
           {R"({"phase":"A","turns":"many"})", "'turns' must be above 0 and at most 100000"},
           {R"({"phase":"A","turns":null})", "'turns' must be above 0 and at most 100000"},
           {R"({"phase":"A","turns":0})", "'turns' must be above 0 and at most 100000"},
           {R"({"phase":"A","turns":100001})", "'turns' must be above 0 and at most 100000"},
           {R"({"phase":"A","phase_shift":"x"})", "'phase_shift' must be a number of degrees"},
           {R"({"phase":"A","pga":"8x"})", "'pga' must be auto, 1x, 2x or 4x"},
           {R"({"phase":"A","pga":2})", "'pga' must be auto, 1x, 2x or 4x"},
       }) {
    Reply reply = this->post(SAVE, body);
    EXPECT_EQ(reply.code, 400) << body;
    EXPECT_EQ(reply.error(), error) << body;
  }
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_FALSE(file_exists());
  EXPECT_EQ(this->call(HTTP_POST, SAVE, R"({"phase":"A","turns":2000})", "text/plain").code, 415);
}

TEST_F(Routes, AResetPutsThePhaseBackToItsYamlValues) {
  write_file(R"({"version":1,"records":[{"phase":"A","turns":2000},{"phase":"B","turns":1500}]})");
  this->rig->boot();

  Reply reply = this->post(RESET, R"({"phase":"A"})");
  ASSERT_EQ(reply.code, 200) << reply.error();
  EXPECT_FALSE(reply.json["phases"][0]["stored"].as<bool>());
  EXPECT_EQ(reply.json["phases"][0]["turns"].as<float>(), 3000);
  EXPECT_TRUE(reply.json["phases"][1]["stored"].as<bool>());
  EXPECT_EQ(this->gain(0), 48995);
  EXPECT_EQ(read_file().find("\"A\""), std::string::npos);

  reply = this->post(RESET, R"({"phase":"C"})");
  EXPECT_EQ(reply.code, 400);
  EXPECT_EQ(reply.error(), "Phase C has no current transformer");
  EXPECT_EQ(this->post(RESET, R"({})").code, 400);
}

TEST_F(Routes, WithoutStorageTheWritesAre503) {
  this->rig->meter.setup();
  this->rig->keeper.setup();  // no mount: the keeper fails
  this->rig->settings.setup();
  this->rig->chip.clear_writes();

  EXPECT_FALSE(this->get()["can_save"].as<bool>());
  for (const char *url : {SAVE, RESET}) {
    Reply reply = this->post(url, R"({"phase":"A","turns":2000})");
    EXPECT_EQ(reply.code, 503) << url;
    EXPECT_EQ(reply.error(), "Meter settings storage unavailable") << url;
  }
  EXPECT_TRUE(this->rig->chip.writes().empty());
}

TEST_F(Routes, ABusyLoopTaskIs503AndChangesNothing) {
  this->rig->boot();
  this->rig->chip.clear_writes();
  this->dashboard->loop_busy = true;

  EXPECT_EQ(this->get().code, 503);
  Reply reply = this->post(SAVE, R"({"phase":"A","turns":2000})");
  EXPECT_EQ(reply.code, 503);
  EXPECT_EQ(reply.error(), "Device busy");
  EXPECT_EQ(this->post(RESET, R"({"phase":"A"})").code, 503);
  EXPECT_TRUE(this->rig->chip.writes().empty());
  EXPECT_FALSE(this->rig->settings.stored(0));
}

TEST_F(Routes, EachRouteTakesItsOneMethod) {
  this->rig->boot();
  EXPECT_EQ(this->call(HTTP_POST, GET, "{}").code, 405);
  EXPECT_EQ(this->get(SAVE).code, 405);
  EXPECT_EQ(this->get(RESET).code, 405);
}

}  // namespace
}  // namespace esphome::meter_settings::testing
