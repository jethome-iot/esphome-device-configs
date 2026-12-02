"""A switch that has the next successful OTA update erase the user partition, for the firmware
that takes the board after it."""

import esphome.codegen as cg

CODEOWNERS = ["@jethome-iot"]

storage_erase_ns = cg.esphome_ns.namespace("storage_erase")
