"""The device dashboard at /, plus its device API under /api/device/."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import web_server_base
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
from esphome.const import CONF_ID, PLATFORM_ESP32, PLATFORM_HOST
from esphome.core import CORE

CODEOWNERS = ["@jethome-iot"]
DEPENDENCIES = ["web_server_base", "web_server"]
AUTO_LOAD = ["web_origin_guard", "loop_job", "firmware_rollback", "chunk_writer"]

CONF_BOARD_INFO_ID = "board_info_id"
CONF_DALLAS_SCAN_ID = "dallas_scan_id"
CONF_MODBUS_MAP = "modbus_map"
CONF_NTP_SERVERS = "ntp_servers"
CONF_STORAGE_ID = "storage_id"
CONF_TIMEZONE_SETTINGS = "timezone_settings"
CONF_URL_PREFIX = "url_prefix"
CONF_VIRTUAL_INPUTS = "virtual_inputs"
CONF_METER_SETTINGS = "meter_settings"

# The components whose screens the page draws, and the setter each one's prefix goes to.
# Read off the config rather than wired in by hand: they are configured in packages of their
# own, and a device may include any of them without the others.
SERVED_BY = {
    "web_file_browser": "set_files_url_prefix",
    "web_automation_editor": "set_automations_url_prefix",
    "web_climate_editor": "set_climates_url_prefix",
    "web_schedule_editor": "set_schedules_url_prefix",
}

web_device_dashboard_ns = cg.esphome_ns.namespace("web_device_dashboard")
WebDeviceDashboard = web_device_dashboard_ns.class_("WebDeviceDashboard", cg.Component)
# Named, not imported: the components are optional, and a config without them has nothing to
# import.
JetHomeBoardInfo = cg.esphome_ns.namespace("jethome_board_info").class_(
    "JetHomeBoardInfo", cg.Component
)
FilesystemStorageAbstract = cg.esphome_ns.namespace(
    "filesystem_storage_abstract"
).class_("FilesystemStorageAbstract", cg.Component)
DallasScan = cg.esphome_ns.namespace("dallas_scan").class_(
    "DallasScan", cg.PollingComponent
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WebDeviceDashboard),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
                web_server_base.WebServerBase
            ),
            cv.Optional(CONF_BOARD_INFO_ID): cv.use_id(JetHomeBoardInfo),
            cv.Optional(CONF_STORAGE_ID): cv.use_id(FilesystemStorageAbstract),
            cv.Optional(CONF_DALLAS_SCAN_ID): cv.use_id(DallasScan),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32, PLATFORM_HOST]),  # host: the test suite
)


async def to_code(config):
    web_base = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
    var = cg.new_Pvariable(config[CONF_ID], web_base)
    if CONF_BOARD_INFO_ID in config:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_BOARD_INFO")
        board = await cg.get_variable(config[CONF_BOARD_INFO_ID])
        cg.add(var.set_board_info(board))
    if CONF_STORAGE_ID in config:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_STORAGE")
        storage = await cg.get_variable(config[CONF_STORAGE_ID])
        cg.add(var.set_storage(storage))
    if CONF_DALLAS_SCAN_ID in config:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_TEMPERATURE_SLOTS")
        slots = await cg.get_variable(config[CONF_DALLAS_SCAN_ID])
        cg.add(var.set_temperature_slots(slots))
    for component, setter in SERVED_BY.items():
        served = CORE.config.get(component)
        if served is not None:
            cg.add(getattr(var, setter)(served[CONF_URL_PREFIX]))
    # Read off the config like SERVED_BY: the map sits in the Modbus package, next to its server.
    if (modbus_map := CORE.config.get(CONF_MODBUS_MAP)) is not None:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_MODBUS_MAP")
        cg.add(var.set_modbus_map(await cg.get_variable(modbus_map[CONF_ID])))
    # The same for the zone: it sits in the time package, next to the clocks.
    if (timezone := CORE.config.get(CONF_TIMEZONE_SETTINGS)) is not None:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_TIMEZONE")
        cg.add(var.set_timezone_settings(await cg.get_variable(timezone[CONF_ID])))
        # The servers ride on the same route, so only with a zone.
        if (servers := CORE.config.get(CONF_NTP_SERVERS)) is not None:
            cg.add_define("USE_WEB_DEVICE_DASHBOARD_NTP")
            cg.add(var.set_ntp_servers(await cg.get_variable(servers[CONF_ID])))
    # And for the virtual inputs, which sit in a package of their own.
    if (virtual_inputs := CORE.config.get(CONF_VIRTUAL_INPUTS)) is not None:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_VIRTUAL_INPUTS")
        cg.add(var.set_virtual_inputs(await cg.get_variable(virtual_inputs[CONF_ID])))
    # And for the meter's transformers, which sit beside the meter.
    if (meter := CORE.config.get(CONF_METER_SETTINGS)) is not None:
        cg.add_define("USE_WEB_DEVICE_DASHBOARD_METER")
        cg.add(var.set_meter_settings(await cg.get_variable(meter[CONF_ID])))
    await cg.register_component(var, config)
