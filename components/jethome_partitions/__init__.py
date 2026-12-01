"""The JetHome 16 MB partition table, shared with jetcontrol-cpp so a board can take either
firmware by an OTA update: the table cannot change after a board is flashed."""

import csv
import hashlib
from pathlib import Path
from typing import NamedTuple

from esphome.components import esp32
import esphome.config_validation as cv
from esphome.const import CONF_FRAMEWORK
from esphome.core import HexInt
import esphome.final_validate as fv

CODEOWNERS = ["@jethome-iot"]
DEPENDENCIES = ["esp32"]

# jetcontrol-cpp devices/esp32/partitions/jethome-16mb-ota.csv at baf79a18d44a431c9ded0eb043c920f6e1b73fc8,
# copied byte for byte: a change there is copied here, never edited here.
TABLE_FILE = Path(__file__).resolve().parent / "jethome-16mb-ota.csv"
TABLE_SHA256 = "1828fc514e1f3a245749c22e8ff7ead368242e29237ce98cba1d66ec3c3136ac"
# The bootloader and the app must be built with the same offset, or the app finds no partitions.
TABLE_OFFSET = 0xE000
FLASH_SIZE = "16MB"

OFFSET_OPTION = "CONFIG_PARTITION_TABLE_OFFSET"


class Partition(NamedTuple):
    name: str
    type: str
    subtype: str
    offset: int
    size: int


def partitions(path: Path = TABLE_FILE) -> list[Partition]:
    """The rows of a partition table CSV, comments and blank lines skipped."""
    rows = []
    with path.open(newline="", encoding="utf-8") as table:
        for fields in csv.reader(table):
            fields = [field.strip() for field in fields]
            if not fields or not fields[0] or fields[0].startswith("#"):
                continue
            name, kind, subtype, offset, size = fields[:5]
            rows.append(Partition(name, kind, subtype, int(offset, 0), int(size, 0)))
    return rows


def find_partition(label: str) -> Partition | None:
    return next((row for row in partitions() if row.name == label), None)


def table_sha256(path: Path = TABLE_FILE) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


CONFIG_SCHEMA = cv.All(
    cv.only_on_esp32,
    cv.only_with_framework(cv.Framework.ESP_IDF),
    cv.Schema({}),
)


def _final_validate(config):
    esp32_config = fv.full_config.get().get(esp32.DOMAIN, {})
    if esp32.CONF_PARTITIONS in esp32_config:
        raise cv.Invalid(
            "jethome_partitions brings the partition table: remove 'partitions:' from 'esp32:'"
        )
    flash_size = esp32_config.get(esp32.CONF_FLASH_SIZE)
    if flash_size != FLASH_SIZE:
        raise cv.Invalid(
            f"jethome_partitions lays out {FLASH_SIZE} of flash; 'esp32: flash_size:' is {flash_size}"
        )
    options = esp32_config.get(CONF_FRAMEWORK, {}).get(esp32.CONF_SDKCONFIG_OPTIONS, {})
    offset = options.get(OFFSET_OPTION)
    if offset is not None:
        try:
            same = int(str(offset), 0) == TABLE_OFFSET
        except ValueError:
            same = False
        if not same:
            raise cv.Invalid(
                f"jethome_partitions places the table at {HexInt(TABLE_OFFSET)}; "
                f"{OFFSET_OPTION} in 'sdkconfig_options' is {offset}"
            )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    esp32.add_extra_build_file("partitions.csv", TABLE_FILE)
    esp32.add_idf_sdkconfig_option(OFFSET_OPTION, HexInt(TABLE_OFFSET))
