"""LittleFS on a dedicated flash partition (ESP-IDF only). The partition is added to the table
here, unless the config fixes the table, in which case it is one of that table's rows."""

import re

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32, filesystem_storage_abstract
from esphome.const import CONF_ID
from esphome.core import CORE
import esphome.final_validate as fv

CODEOWNERS = ["@jethome-iot"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["filesystem_storage_abstract"]

CONF_PARTITION_LABEL = "partition_label"
CONF_PARTITION_SIZE = "partition_size"
CONF_BASE_PATH = "base_path"
CONF_FORMAT_IF_MOUNT_FAILED = "format_if_mount_failed"

LITTLEFS_COMPONENT_VERSION = "1.22.3"
DEFAULT_PARTITION_SIZE = 1024 * 1024
JETHOME_PARTITIONS = "jethome_partitions"

littlefs_storage_ns = cg.esphome_ns.namespace("littlefs_storage")
LittleFSStorage = littlefs_storage_ns.class_(
    "LittleFSStorage", filesystem_storage_abstract.FilesystemStorageAbstract
)


# Binary units: 4MB is 4 MiB, unlike cv.validate_bytes.
def _partition_size(value):
    if isinstance(value, str):
        match = re.fullmatch(r"\s*(\d+)\s*([KM]?)B?\s*", value, re.IGNORECASE)
        if match is None:
            raise cv.Invalid("Expected a size like 4MB, 512KB or a number of bytes")
        value = (
            int(match.group(1))
            * {"": 1, "K": 1024, "M": 1024 * 1024}[match.group(2).upper()]
        )
    size = cv.int_range(min=0x1000)(value)
    if size % 0x1000 != 0:
        raise cv.Invalid("partition_size must be a multiple of 4KB")
    return size


CONFIG_SCHEMA = cv.All(
    cv.only_on_esp32,
    cv.only_with_framework(cv.Framework.ESP_IDF),
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LittleFSStorage),
            cv.Optional(CONF_PARTITION_LABEL, default="littlefs"): cv.string_strict,
            cv.Optional(CONF_PARTITION_SIZE): _partition_size,
            cv.Optional(CONF_BASE_PATH, default="/littlefs"): cv.string,
            cv.Optional(CONF_FORMAT_IF_MOUNT_FAILED, default=True): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
)


def _fixed_table(full_config) -> str | None:
    """What fixes the partition table, if anything does: then no row can be added to it."""
    if JETHOME_PARTITIONS in full_config:
        return JETHOME_PARTITIONS
    # A list of partitions is added to the generated table; a string names a CSV file.
    if isinstance(full_config.get(esp32.DOMAIN, {}).get(esp32.CONF_PARTITIONS), str):
        return "esp32: partitions:"
    return None


def _final_validate(config):
    full_config = fv.full_config.get()
    fixed = _fixed_table(full_config)
    if fixed is None:
        return config
    if CONF_PARTITION_SIZE in config:
        raise cv.Invalid(
            f"partition_size has no effect: the partition table comes from {fixed}, "
            f"so the partition is its row '{config[CONF_PARTITION_LABEL]}'; remove partition_size"
        )
    if fixed == JETHOME_PARTITIONS:
        from esphome.components import jethome_partitions

        row = jethome_partitions.find_partition(config[CONF_PARTITION_LABEL])
        if row is None or not _user_row(row):
            labels = ", ".join(
                p.name for p in jethome_partitions.partitions() if _user_row(p)
            )
            raise cv.Invalid(
                f"partition_label '{config[CONF_PARTITION_LABEL]}' is not a partition of the "
                f"jethome_partitions table a volume can take; those are {labels}"
            )
    return config


# The row jetcontrol-cpp keeps its record store in and this firmware its volume, the one a handover
# erases. Every other row is ESP-IDF's (NVS, the boot slot record, a core dump) or jetcontrol-cpp's
# alone (its history).
VOLUME_SUBTYPE = "0x4a"


def _user_row(row) -> bool:
    return row.type == "data" and row.subtype.lower() == VOLUME_SUBTYPE


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    # Directory functions are libc stubs unless the VFS is built with them.
    esp32.require_vfs_dir()
    esp32.add_idf_component(name="joltwallet/littlefs", ref=LITTLEFS_COMPONENT_VERSION)
    if _fixed_table(CORE.config) is None:
        esp32.add_partition(
            config[CONF_PARTITION_LABEL],
            "data",
            "littlefs",
            config.get(CONF_PARTITION_SIZE, DEFAULT_PARTITION_SIZE),
        )

    cg.add(var.set_partition_label(config[CONF_PARTITION_LABEL]))
    cg.add(var.set_base_path(config[CONF_BASE_PATH]))
    cg.add(var.set_format_if_mount_failed(config[CONF_FORMAT_IF_MOUNT_FAILED]))
