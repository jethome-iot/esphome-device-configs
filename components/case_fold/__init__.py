"""Folds the case of names, the same way on the device and in the dashboard's clients.

It also counts and cuts a name's characters for the rules and the schedules, which limit a name
to a number of them. Nothing to configure: a component that compares or limits names auto-loads it.
"""

import esphome.config_validation as cv

CODEOWNERS = ["@jethome-iot"]

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config):
    pass
