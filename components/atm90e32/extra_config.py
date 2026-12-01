"""JetHome: the IRQ0 and WarnOut pins and the thresholds this copy adds to upstream's atm90e32.

sensor.py extends upstream's schemas with these and calls the codegen below (#382).
"""

import logging
import math

import esphome.codegen as cg
from esphome import pins
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C
from esphome.core import CORE
from esphome.types import ConfigType

from . import CONF_ATM90E32_ID

_LOGGER = logging.getLogger(__name__)

CONF_IRQ0_PIN = "irq0_pin"
CONF_WARNOUT_PIN = "warnout_pin"
CONF_VOLTAGE_PHASE_LOSS_V = "voltage_phase_loss_v"
CONF_NEUTRAL_CURRENT_WARNING = "neutral_current_warning"

# Both are the chip's outputs, high when asserted; a board that inverts them says so in the pin.
PIN_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_IRQ0_PIN): pins.gpio_input_pin_schema,
        cv.Optional(CONF_WARNOUT_PIN): pins.gpio_input_pin_schema,
    }
)

THRESHOLDS_SCHEMA = cv.Schema(
    {
        # PhaseLossTh (09H): a phase whose voltage falls below this is lost (p. 45).
        cv.Optional(CONF_VOLTAGE_PHASE_LOSS_V): cv.All(
            cv.voltage, cv.positive_not_null_float
        ),
        # InWarnTh (0AH): the calculated neutral current above which INOv0ST sets, in mA (p. 46).
        cv.Optional(CONF_NEUTRAL_CURRENT_WARNING): cv.All(
            cv.current, cv.float_range(min=0, min_included=False, max=65.535)
        ),
    }
)


def validate_thresholds(config: ConfigType) -> ConfigType:
    """Refuses a phase loss level PhaseLossTh cannot hold, as upstream refuses a sag level."""
    level = config["thresholds"].get(CONF_VOLTAGE_PHASE_LOSS_V)
    if level is None:
        return config
    gains = [
        config[phase]["gain_voltage"]
        for phase in (CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C)
        if phase in config
    ]
    if not gains or 0 in gains:
        raise cv.Invalid(
            f"thresholds.{CONF_VOLTAGE_PHASE_LOSS_V} needs at least one phase and a nonzero "
            "gain_voltage on every configured phase."
        )
    # The register is written at the lowest gain, which gives the lowest ceiling.
    limit = 65535 * min(gains) / (100 * math.sqrt(2) * 16384)
    if level > limit:
        raise cv.Invalid(
            f"thresholds.{CONF_VOLTAGE_PHASE_LOSS_V} ({level:.1f}) cannot fit the 16-bit register "
            f"with gain_voltage: {min(gains)}; the highest value that fits is {limit:.1f}."
        )
    return config


def _has_status_flags(meter_id: str) -> bool:
    for entry in CORE.config.get("binary_sensor", []) or []:
        if entry.get("platform") != "atm90e32":
            continue
        ref = entry.get(CONF_ATM90E32_ID)
        if ref is not None and str(ref) == meter_id:
            return True
    return False


async def to_code(var: cg.MockObj, config: ConfigType, thresholds: ConfigType) -> None:
    # The pins only make the status flags immediate; without the binary_sensor platform they do
    # nothing, which a config should not have to discover on the meter.
    pins = [key for key in (CONF_IRQ0_PIN, CONF_WARNOUT_PIN) if key in config]
    if pins and not _has_status_flags(str(config[CONF_ID])):
        _LOGGER.warning(
            "atm90e32 %s: %s set, but no atm90e32 binary_sensor reads this meter's status flags; "
            "the pins do nothing without one.",
            config[CONF_ID],
            " and ".join(pins),
        )
    if CONF_IRQ0_PIN in config:
        cg.add(var.set_irq0_pin(await cg.gpio_pin_expression(config[CONF_IRQ0_PIN])))
    if CONF_WARNOUT_PIN in config:
        cg.add(
            var.set_warnout_pin(await cg.gpio_pin_expression(config[CONF_WARNOUT_PIN]))
        )
    if CONF_VOLTAGE_PHASE_LOSS_V in thresholds:
        cg.add(var.set_threshold_phase_loss_v(thresholds[CONF_VOLTAGE_PHASE_LOSS_V]))
    if CONF_NEUTRAL_CURRENT_WARNING in thresholds:
        cg.add(
            var.set_threshold_neutral_current_a(
                thresholds[CONF_NEUTRAL_CURRENT_WARNING]
            )
        )
