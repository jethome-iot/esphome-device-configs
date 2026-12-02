#include "meter_settings.h"

#include "esphome/core/alloc_helpers.h"
#include "esphome/core/log.h"

namespace esphome::meter_settings {

static const char *const TAG = "meter_settings";
static_assert(PGA_AUTO == atm90e32::ATM90E32Component::PGA_AUTO, "meter.json's auto is the meter's");

// The select's options, in the order of its index: auto, then the PGA codes 0-2.
static const char *const PGA_OPTIONS[] = {"auto", "1x", "2x", "4x"};

static size_t pga_index(uint8_t pga) { return pga == PGA_AUTO ? 0 : pga + 1u; }

// --- The entities ---

void MeterNumber::control(float value) { this->parent_->control_number_(this->phase_, this->field_, value); }

MeterSelect::MeterSelect(MeterSettings *parent, uint8_t phase) : parent_(parent), phase_(phase) {
  this->traits.set_options_static(PGA_OPTIONS, 4);
}

void MeterSelect::control(size_t index) { this->parent_->control_pga_(this->phase_, index); }

// --- Setup ---

void MeterSettings::set_keeper(config_json::ConfigJsonKeeper *keeper) {
  this->keeper_ = keeper;
  keeper->add_settings(&this->file_);
}

void MeterSettings::setup() {
  // Before any change: what reset() goes back to.
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    const auto ct = this->meter_->get_current_transformer(phase);
    this->has_[phase] = ct.turns > 0;
    this->defaults_[phase] = {ct.turns, ct.phase_shift, ct.pga};
  }
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    const PhaseRecord record = this->file_.record(phase);
    if (record.empty())
      continue;
    const char name = phase_letter(phase);
    if (!this->has_[phase]) {
      ESP_LOGW(TAG, "meter.json: phase %c has no current transformer; its record is ignored", name);
      this->file_.set_record(phase, PhaseRecord{});
      continue;
    }
    // Every write would be refused, and dropping the records would lose them at the next save.
    if (this->meter_->is_failed()) {
      ESP_LOGW(TAG, "meter.json: phase %c not applied, the meter failed setup", name);
      continue;
    }
    if (!this->write_(phase, this->merge_(phase, record))) {
      ESP_LOGW(TAG, "meter.json: the meter refused phase %c's record; the YAML values stay", name);
      this->file_.set_record(phase, PhaseRecord{});
    }
  }
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    if (this->has_[phase])
      this->publish_(phase);
  }
}

void MeterSettings::dump_config() {
  ESP_LOGCONFIG(TAG, "Meter settings:");
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    if (!this->has_[phase])
      continue;
    const Setting setting = this->setting(phase);
    ESP_LOGCONFIG(TAG, "  Phase %c: %.2f turns, phase shift %.3f°, PGA %s%s", phase_letter(phase), setting.turns,
                  setting.phase_shift, pga_name(setting.pga), this->stored(phase) ? " (meter.json)" : "");
  }
}

// --- Reading and changing ---

MeterSettings::Setting MeterSettings::merge_(uint8_t phase, const PhaseRecord &record) const {
  const Setting &defaults = this->defaults_[phase];
  return {record.turns.value_or(defaults.turns), record.phase_shift.value_or(defaults.phase_shift),
          record.pga.value_or(defaults.pga)};
}

MeterSettings::Setting MeterSettings::setting(uint8_t phase) const {
  return this->merge_(phase, this->file_.record(phase));
}

MeterSettings::Setting MeterSettings::active(uint8_t phase) const {
  if (this->meter_ == nullptr || this->meter_->is_failed())
    return this->setting(phase);
  const auto running = this->meter_->get_current_transformer(phase);
  return {running.turns, running.phase_shift, running.pga};
}

static bool same(const atm90e32::ATM90E32Component::CurrentTransformerSetting &a,
                 const atm90e32::ATM90E32Component::CurrentTransformerSetting &b) {
  return a.turns == b.turns && a.phase_shift == b.phase_shift && a.pga == b.pga;
}

bool MeterSettings::write_(uint8_t phase, const Setting &next) {
  const auto before = this->meter_->get_current_transformer(phase);
  if (this->meter_->apply_current_transformer(phase, next.turns, next.phase_shift, next.pga))
    return true;
  // A write the chip did not read back still moved the meter's model: back to what it ran.
  if (!same(before, this->meter_->get_current_transformer(phase)) &&
      !this->meter_->apply_current_transformer(phase, before.turns, before.phase_shift, before.pga))
    ESP_LOGE(TAG, "Phase %c: the previous transformer setting did not go back either", phase_letter(phase));
  return false;
}

bool MeterSettings::change(uint8_t phase, const PhaseRecord &update, std::string *error) {
  auto fail = [error](std::string why) {
    ESP_LOGW(TAG, "%s", why.c_str());
    if (error != nullptr)
      *error = std::move(why);
    return false;
  };
  if (!this->has_phase(phase))
    return fail(str_sprintf("Phase %c has no current transformer", phase < PHASES ? phase_letter(phase) : '?'));
  const char name = phase_letter(phase);
  if (update.empty())
    return fail("Nothing to change: give turns, phase_shift or pga");
  if (update.turns.has_value() && !valid_turns(*update.turns))
    return fail(str_sprintf("'turns' must be above 0 and at most %.0f", MAX_TURNS));
  if (update.phase_shift.has_value() && !valid_phase_shift(*update.phase_shift))
    return fail("'phase_shift' must be a number of degrees");
  if (update.pga.has_value() && pga_name(*update.pga) == nullptr)
    return fail("'pga' must be auto, 1x, 2x or 4x");

  PhaseRecord record = this->file_.record(phase);
  if (update.turns.has_value())
    record.turns = update.turns;
  if (update.phase_shift.has_value())
    record.phase_shift = update.phase_shift;
  if (update.pga.has_value())
    record.pga = update.pga;
  const Setting next = this->merge_(phase, record);
  if (!this->write_(phase, next)) {
    return fail(
        str_sprintf("The meter refused phase %c at %.2f turns, phase shift %.3f, PGA %s; the device log says why", name,
                    next.turns, next.phase_shift, pga_name(next.pga)));
  }
  this->file_.set_record(phase, record);
  this->file_.mark_dirty();
  // Without storage the keeper logs that the change lasts until the next reboot.
  if (this->keeper_ != nullptr)
    this->keeper_->save(this->file_.get_key());
  ESP_LOGI(TAG, "Phase %c: %.2f turns, phase shift %.3f, PGA %s", name, next.turns, next.phase_shift,
           pga_name(next.pga));
  this->publish_(phase);
  return true;
}

bool MeterSettings::reset(uint8_t phase, std::string *error) {
  if (!this->has_phase(phase)) {
    const std::string why =
        str_sprintf("Phase %c has no current transformer", phase < PHASES ? phase_letter(phase) : '?');
    ESP_LOGW(TAG, "%s", why.c_str());
    if (error != nullptr)
      *error = why;
    return false;
  }
  const char name = phase_letter(phase);
  // The record goes only once the chip runs the YAML values: a refused reset leaves both the meter
  // and meter.json on the setting it had, so what is reported is what runs, and a retry can follow.
  const bool ok = this->write_(phase, this->defaults_[phase]);
  if (!ok) {
    this->publish_(phase);
    const std::string why = str_sprintf("The meter refused phase %c's YAML values; the device log says why", name);
    ESP_LOGW(TAG, "%s", why.c_str());
    if (error != nullptr)
      *error = why;
    return false;
  }
  if (this->stored(phase)) {
    this->file_.set_record(phase, PhaseRecord{});
    this->file_.mark_dirty();
    if (this->keeper_ != nullptr)
      this->keeper_->save(this->file_.get_key());
  }
  this->publish_(phase);
  ESP_LOGI(TAG, "Phase %c back to its YAML values", name);
  return true;
}

void MeterSettings::publish_(uint8_t phase) {
  const Setting setting = this->active(phase);
  const Entities &entities = this->entities_[phase];
  if (entities.turns != nullptr)
    entities.turns->publish_state(setting.turns);
  if (entities.phase_shift != nullptr)
    entities.phase_shift->publish_state(setting.phase_shift);
  if (entities.pga != nullptr)
    entities.pga->publish_state(pga_index(setting.pga));
}

void MeterSettings::control_number_(uint8_t phase, NumberField field, float value) {
  PhaseRecord update;
  if (field == NumberField::TURNS) {
    update.turns = value;
  } else {
    update.phase_shift = value;
  }
  // A refused value: the entity shows the one still in force.
  if (!this->change(phase, update))
    this->publish_(phase);
}

void MeterSettings::control_pga_(uint8_t phase, size_t index) {
  PhaseRecord update;
  update.pga = index == 0 ? PGA_AUTO : static_cast<uint8_t>(index - 1);
  if (!this->change(phase, update))
    this->publish_(phase);
}

}  // namespace esphome::meter_settings
