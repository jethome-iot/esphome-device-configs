"""The current transformers of an atm90e32 as the user sets them, kept in meter.json and written to the chip."""

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import number, select
from esphome.components.atm90e32 import extra_config
from esphome.const import (
    CONF_ID,
    CONF_LINE_FREQUENCY,
    CONF_MODE,
    CONF_PHASE_A,
    CONF_PHASE_B,
    CONF_PHASE_C,
    CONF_PLATFORM,
    ENTITY_CATEGORY_CONFIG,
    PLATFORM_ESP32,
    PLATFORM_HOST,
)
from esphome.core import CORE
from esphome.types import ConfigType

CODEOWNERS = ["@jethome-iot"]
DEPENDENCIES = ["config_json"]
AUTO_LOAD = ["json", "number", "select"]

CONF_METER_ID = "meter_id"
CONF_CONFIG_JSON_ID = "config_json_id"
CONF_TURNS = extra_config.CONF_TURNS
CONF_PHASE_SHIFT = extra_config.CONF_PHASE_SHIFT
CONF_PGA = extra_config.CONF_PGA
PHASES = {CONF_PHASE_A: 0, CONF_PHASE_B: 1, CONF_PHASE_C: 2}
# What meter.json and the dashboard take; the C++ checks the same.
MAX_TURNS = 100000
TURNS_STEP = 0.01
PHASE_SHIFT_STEP = 0.001

meter_settings_ns = cg.esphome_ns.namespace("meter_settings")
MeterSettings = meter_settings_ns.class_("MeterSettings", cg.Component)
MeterNumber = meter_settings_ns.class_("MeterNumber", number.Number)
MeterSelect = meter_settings_ns.class_("MeterSelect", select.Select)
NumberField = meter_settings_ns.enum("NumberField", is_class=True)
# Named here rather than imported, as virtual_inputs does.
ATM90E32Component = cg.esphome_ns.namespace("atm90e32").class_(
    "ATM90E32Component", cg.Component
)
ConfigJsonKeeper = cg.esphome_ns.namespace("config_json").class_(
    "ConfigJsonKeeper", cg.Component
)

# A box, not a slider: turns run to 100000 in hundredths.
BOX_MODE = {
    cv.Optional(CONF_MODE, default="BOX"): cv.enum(number.NUMBER_MODES, upper=True)
}

PHASE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_TURNS): number.number_schema(
            MeterNumber,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:transfer",
        ).extend(BOX_MODE),
        cv.Optional(CONF_PHASE_SHIFT): number.number_schema(
            MeterNumber,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:sine-wave",
            unit_of_measurement="°",
        ).extend(BOX_MODE),
        cv.Optional(CONF_PGA): select.select_schema(
            MeterSelect,
            entity_category=ENTITY_CATEGORY_CONFIG,
            icon="mdi:amplifier",
        ),
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MeterSettings),
            cv.Required(CONF_METER_ID): cv.use_id(ATM90E32Component),
            cv.GenerateID(CONF_CONFIG_JSON_ID): cv.use_id(ConfigJsonKeeper),
            **{cv.Optional(key): PHASE_SCHEMA for key in PHASES},
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32, PLATFORM_HOST]),  # host: the test suite
)


def meter_config(full_config, meter_id):
    """The atm90e32 sensor platform entry with that id, or None."""
    for entry in full_config.get("sensor") or []:
        if entry.get(CONF_PLATFORM) == "atm90e32" and str(entry.get(CONF_ID)) == str(
            meter_id
        ):
            return entry
    return None


def _final_validate(config):
    meter_id = config[CONF_METER_ID]
    meter = meter_config(fv.full_config.get(), meter_id)
    if meter is None:
        raise cv.Invalid(
            f"'{meter_id}' is not an atm90e32 sensor platform", path=[CONF_METER_ID]
        )
    with_transformer = [
        key
        for key in PHASES
        if extra_config.CONF_CURRENT_TRANSFORMER in (meter.get(key) or {})
    ]
    if not with_transformer:
        raise cv.Invalid(
            f"atm90e32 '{meter_id}' has no phase with a current_transformer: "
            "there is nothing to set",
            path=[CONF_METER_ID],
        )
    for key in PHASES:
        if key in config and key not in with_transformer:
            raise cv.Invalid(
                f"atm90e32 '{meter_id}' has no current_transformer on {key}",
                path=[key],
            )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def phase_shift_bounds(
    meter: ConfigType, key: str, max_shift: float
) -> tuple[float, float]:
    """The shift entity's range: PhiX takes the board's phase_compensation plus the shift, so the
    shift's own range is the chip's, moved by the board's part."""
    board = meter.get(key, {}).get(extra_config.CONF_PHASE_COMPENSATION, 0.0)
    return round(-max_shift - board, 3), round(max_shift - board, 3)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_meter(await cg.get_variable(config[CONF_METER_ID])))
    cg.add(var.set_keeper(await cg.get_variable(config[CONF_CONFIG_JSON_ID])))
    meter = meter_config(CORE.config, config[CONF_METER_ID])
    line_frequency = meter[CONF_LINE_FREQUENCY].enum_value
    cg.add(var.set_line_frequency(line_frequency))
    max_shift = extra_config.max_phase_compensation(line_frequency)

    for key, phase in PHASES.items():
        conf = config.get(key)
        if conf is None:
            continue
        if turns := conf.get(CONF_TURNS):
            entity = await number.new_number(
                turns,
                var,
                phase,
                NumberField.TURNS,
                min_value=TURNS_STEP,
                max_value=MAX_TURNS,
                step=TURNS_STEP,
            )
            cg.add(var.set_turns_number(phase, entity))
        if shift := conf.get(CONF_PHASE_SHIFT):
            low, high = phase_shift_bounds(meter, key, max_shift)
            entity = await number.new_number(
                shift,
                var,
                phase,
                NumberField.PHASE_SHIFT,
                min_value=low,
                max_value=high,
                step=PHASE_SHIFT_STEP,
            )
            cg.add(var.set_phase_shift_number(phase, entity))
        if pga := conf.get(CONF_PGA):
            # The options are the C++ class's own, in the order its index maps to the PGA.
            entity = await select.new_select(pga, var, phase, options=[])
            cg.add(var.set_pga_select(phase, entity))
