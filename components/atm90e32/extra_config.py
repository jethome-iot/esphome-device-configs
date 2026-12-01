"""JetHome: the IRQ0 and WarnOut pins and the thresholds this copy adds to upstream's atm90e32.

sensor.py extends upstream's schemas with these and calls the codegen below (#382).
"""

import esphome.codegen as cg
from esphome import pins
import esphome.config_validation as cv
from esphome.types import ConfigType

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


async def to_code(var: cg.MockObj, config: ConfigType, thresholds: ConfigType) -> None:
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
