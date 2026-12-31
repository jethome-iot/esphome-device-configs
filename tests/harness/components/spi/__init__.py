"""Host stand-in for upstream's spi, which validates for ESP32, ESP8266, nRF52 and RP2 only.

An SPI device component then builds on the host as it is: its schema and codegen call the
helpers below, which keep upstream's names and arguments, and its C++ sees an `SPIDevice` with
upstream's transfer methods. Nothing opens a bus. A case attaches a `spi::HostSPITarget` to the
device, and every byte the component clocks goes to that fake chip.
"""

from typing import Any

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.const import CONF_CS_PIN, CONF_ID, CONF_SPI_ID
from esphome.types import ConfigType

CODEOWNERS = []
MULTI_CONF = True

spi_ns = cg.esphome_ns.namespace("spi")
SPIComponent = spi_ns.class_("SPIComponent", cg.Component)
SPIDevice = spi_ns.class_("SPIDevice")

CONFIG_SCHEMA = cv.Schema({cv.GenerateID(): cv.declare_id(SPIComponent)}).extend(
    cv.COMPONENT_SCHEMA
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)


def spi_device_schema(
    cs_pin_required: bool = True,
    default_data_rate: Any = cv.UNDEFINED,
    default_mode: Any = cv.UNDEFINED,
    mode: str = "single",
) -> cv.Schema:
    # Upstream's keys, so a device's config reads the same; the rate and mode go nowhere.
    cs_pin_option = cv.Required if cs_pin_required else cv.Optional
    return cv.Schema(
        {
            cv.GenerateID(CONF_SPI_ID): cv.use_id(SPIComponent),
            cv.Optional("data_rate", default=default_data_rate): cv.frequency,
            cv.Optional("spi_mode", default=default_mode): cv.string,
            cs_pin_option(CONF_CS_PIN): pins.gpio_output_pin_schema,
        }
    )


def final_validate_device_schema(
    name: str, *, require_mosi: bool, require_miso: bool
) -> cv.Schema:
    return cv.Schema({}, extra=cv.ALLOW_EXTRA)


async def register_spi_device(
    var: cg.MockObj, config: ConfigType, write_only: bool = False
) -> None:
    await cg.add_variable(var.set_spi_parent, config[CONF_SPI_ID])
    await cg.add_pin(var.set_cs_pin, config.get(CONF_CS_PIN))


async def new_spi_component(config: ConfigType, *args: Any) -> cg.MockObj:
    var = cg.new_Pvariable(config[CONF_ID], *args)
    await cg.register_component(var, config)
    await register_spi_device(var, config)
    return var
