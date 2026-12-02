#include <gtest/gtest.h>
#include <algorithm>
#include <string>
#include <vector>
#include "esphome/components/logger/logger.h"
#include "esphome/components/ota/ota_backend.h"
#include "esphome/components/storage_erase/storage_erase.h"

namespace esphome::storage_erase::testing {

// Every line logged since clear(). Registered once: the logger keeps its listeners.
class Log {
 public:
  std::vector<std::string> lines;

  static Log &instance() {
    static Log *log = [] {
      auto *l = new Log();
      logger::global_logger->add_log_callback(l, &Log::on_log);
      return l;
    }();
    return *log;
  }
  bool has(const char *needle) const {
    return std::any_of(this->lines.begin(), this->lines.end(),
                       [needle](const std::string &line) { return line.find(needle) != std::string::npos; });
  }

 protected:
  static void on_log(void *self, uint8_t level, const char *tag, const char *message, size_t length) {
    static_cast<Log *>(self)->lines.emplace_back(message, length);
  }
};

// A switch over a counted release and erase. The switch is kept alive for the whole run: the
// global OTA callback holds every switch that set up, and a listener must outlive it.
struct Rig {
  StorageEraseSwitch *sw{new StorageEraseSwitch()};
  int releases{0};
  int erases{0};
  int quiesces{0};
  // What ran first at the powerdown: the web server's stop must come before the erase.
  bool quiesced_before_erase{false};
  EraseOutcome outcome{true, 4194304, nullptr};

  Rig() {
    this->sw->set_target("jc_store");
    this->sw->set_releaser([this]() { this->releases++; });
    this->sw->set_quiesce([this]() { this->quiesces++; });
    this->sw->set_eraser([this]() {
      this->quiesced_before_erase = this->quiesces > 0;
      this->erases++;
      return this->outcome;
    });
    this->sw->setup();
  }
  // Disarmed and off before the Rig goes: a later case's report reaches this switch too.
  ~Rig() {
    this->sw->publish_state(false);
    if (this->releases > this->erases)
      this->sw->on_powerdown();
  }
};

TEST(StorageErase, StartsOffAtEveryBoot) {
  Rig rig;
  EXPECT_FALSE(rig.sw->state);
  // What the last run left does not survive the next boot's setup.
  rig.sw->publish_state(true);
  rig.sw->setup();
  EXPECT_FALSE(rig.sw->state);
}

TEST(StorageErase, StaysOnUntilTurnedOff) {
  Rig rig;
  rig.sw->turn_on();
  EXPECT_TRUE(rig.sw->state);
  // Nothing turns it off by itself: other OTA states and the scheduler leave it on.
  for (auto state : {ota::OTA_STARTED, ota::OTA_IN_PROGRESS})
    rig.sw->on_ota_state(state);
  App.scheduler.call(millis() + 24u * 3600u * 1000u);
  EXPECT_TRUE(rig.sw->state);
  rig.sw->turn_off();
  EXPECT_FALSE(rig.sw->state);
}

TEST(StorageErase, NothingHappensWithTheSwitchOff) {
  Rig rig;
  rig.sw->on_ota_state(ota::OTA_COMPLETED);
  rig.sw->on_powerdown();
  EXPECT_EQ(rig.releases, 0);
  EXPECT_EQ(rig.erases, 0);
  // An ordinary reboot leaves the web server alone.
  EXPECT_EQ(rig.quiesces, 0);
}

TEST(StorageErase, TurningItOffWithdrawsTheRequest) {
  Rig rig;
  rig.sw->turn_on();
  rig.sw->turn_off();
  rig.sw->on_ota_state(ota::OTA_COMPLETED);
  rig.sw->on_powerdown();
  EXPECT_EQ(rig.erases, 0);
}

TEST(StorageErase, AFailedUpdateErasesNothing) {
  Rig rig;
  rig.sw->turn_on();
  for (auto state : {ota::OTA_STARTED, ota::OTA_IN_PROGRESS, ota::OTA_ABORT, ota::OTA_ERROR})
    rig.sw->on_ota_state(state);
  rig.sw->on_powerdown();
  EXPECT_EQ(rig.releases, 0);
  EXPECT_EQ(rig.erases, 0);
  // Still on for the next attempt.
  EXPECT_TRUE(rig.sw->state);
}

TEST(StorageErase, ACompletedUpdateReleasesNowAndErasesAtTheReboot) {
  Log::instance().lines.clear();
  Rig rig;
  rig.sw->turn_on();
  rig.sw->on_ota_state(ota::OTA_COMPLETED);
  // Released at once, so no new file opens; erased only after the shutdown hooks have flushed.
  EXPECT_EQ(rig.releases, 1);
  EXPECT_EQ(rig.erases, 0);
  EXPECT_FALSE(rig.sw->state);
  EXPECT_EQ(rig.quiesces, 0);
  rig.sw->on_powerdown();
  EXPECT_EQ(rig.erases, 1);
  // The web server stopped, letting a file request still running finish, before the erase.
  EXPECT_EQ(rig.quiesces, 1);
  EXPECT_TRUE(rig.quiesced_before_erase);
  EXPECT_TRUE(Log::instance().has("Erased 'jc_store': 4194304 bytes in "));
  // Fired once: another report and another powerdown find nothing to do.
  rig.sw->on_ota_state(ota::OTA_COMPLETED);
  rig.sw->on_powerdown();
  EXPECT_EQ(rig.releases, 1);
  EXPECT_EQ(rig.erases, 1);
}

TEST(StorageErase, EveryOtaPathReachesItThroughTheGlobalListener) {
  Rig rig;
  rig.sw->turn_on();
  ota::get_global_ota_callback()->notify_ota_state(ota::OTA_COMPLETED, 100.0f, 0, nullptr);
  EXPECT_EQ(rig.releases, 1);
  rig.sw->on_powerdown();
  EXPECT_EQ(rig.erases, 1);
}

TEST(StorageErase, AnEraseThatStopsIsLogged) {
  Log::instance().lines.clear();
  Rig rig;
  rig.outcome = EraseOutcome{false, 65536, "ESP_ERR_FLASH_OP_FAIL"};
  rig.sw->turn_on();
  rig.sw->on_ota_state(ota::OTA_COMPLETED);
  rig.sw->on_powerdown();
  EXPECT_FALSE(rig.sw->state);
  EXPECT_TRUE(Log::instance().has("Erasing 'jc_store' stopped after 65536 bytes in "));
  EXPECT_TRUE(Log::instance().has("ESP_ERR_FLASH_OP_FAIL"));
}

}  // namespace esphome::storage_erase::testing
