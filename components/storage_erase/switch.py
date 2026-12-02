import esphome.codegen as cg
from esphome.components import ota, switch
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.const import (
    CONF_INITIAL_STATE,
    CONF_RESTORE_MODE,
    CONF_RESTORE_STATE,
    ENTITY_CATEGORY_CONFIG,
)

from . import storage_erase_ns

DEPENDENCIES = ["ota"]

CONF_STORAGE = "storage"

StorageEraseSwitch = storage_erase_ns.class_(
    "StorageEraseSwitch", switch.Switch, cg.Component
)
EraseOutcome = storage_erase_ns.struct("EraseOutcome")
LittleFSStorage = cg.esphome_ns.namespace("littlefs_storage").class_("LittleFSStorage")


def _never_restored(config):
    # A request left on and restored would erase the files at an ordinary update later.
    # initial_state first: ESPHome turns it into a restore_state of its own.
    for key in (CONF_INITIAL_STATE, CONF_RESTORE_STATE):
        if key in config:
            raise cv.Invalid(
                f"the erase request is never restored: every boot starts with it off, so it "
                f"takes no {key}",
                path=[key],
            )
    if str(config.get(CONF_RESTORE_MODE, "ALWAYS_OFF")) != "ALWAYS_OFF":
        raise cv.Invalid(
            "the erase request is never restored: every boot starts with it off, so restore_mode "
            "can only be ALWAYS_OFF",
            path=[CONF_RESTORE_MODE],
        )
    return config


CONFIG_SCHEMA = cv.All(
    switch.switch_schema(
        StorageEraseSwitch,
        block_inverted=True,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon="mdi:delete-alert",
    )
    .extend({cv.Required(CONF_STORAGE): cv.use_id(LittleFSStorage)})
    .extend(cv.COMPONENT_SCHEMA),
    _never_restored,
)


async def to_code(config):
    var = await switch.new_switch(config)
    await cg.register_component(var, config)
    storage = await cg.get_variable(config[CONF_STORAGE])
    cg.add(var.set_target(storage.get_partition_label()))
    cg.add(var.set_releaser(cg.RawExpression(f"[]() {{ {storage}->release(); }}")))
    cg.add(
        var.set_eraser(
            cg.RawExpression(
                f"[]() -> {EraseOutcome} {{ auto r = {storage}->erase_partition(); "
                "return {r.ok, r.bytes, r.error}; }"
            )
        )
    )
    if "web_server_base" in CORE.loaded_integrations:
        cg.add(
            var.set_quiesce(
                cg.RawExpression(
                    "[]() { auto *base = esphome::web_server_base::global_web_server_base; "
                    "if (base != nullptr && base->get_server() != nullptr) "
                    "base->get_server()->end(); }"
                )
            )
        )
    ota.request_ota_state_listeners()
