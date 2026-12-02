"""Test-only key that pulls storage_erase into a host build: its switch needs a littlefs_storage,
which the host platform has none of, so the cases build the switch themselves."""

from esphome.components import ota
import esphome.config_validation as cv

AUTO_LOAD = ["storage_erase", "switch"]

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config):
    ota.request_ota_state_listeners()
