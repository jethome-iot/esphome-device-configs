"""Test-only key that pulls chunk_writer into a host build: it has none of its own. json for the
cases, which write documents through it."""

import esphome.config_validation as cv

AUTO_LOAD = ["chunk_writer", "json"]

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config):
    pass
