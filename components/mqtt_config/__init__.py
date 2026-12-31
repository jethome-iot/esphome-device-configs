"""The MQTT client's settings, kept on the device and set from the dashboard.

The stock `mqtt:` client is compiled idle with an empty broker; this component applies the
stored settings at boot and turns the client on when they say so. final_validate holds the
`mqtt:` block to the shape that makes that safe.
"""

import re

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import logger, mqtt
from esphome.components.const import CONF_VERIFY_SSL
from esphome.const import (
    CONF_BIRTH_MESSAGE,
    CONF_BROKER,
    CONF_CERTIFICATE_AUTHORITY,
    CONF_CLEAN_SESSION,
    CONF_CLIENT_CERTIFICATE,
    CONF_CLIENT_CERTIFICATE_KEY,
    CONF_CLIENT_ID,
    CONF_COMMAND_TOPIC,
    CONF_DISCOVER_IP,
    CONF_DISCOVERY,
    CONF_DISCOVERY_RETAIN,
    CONF_DISCOVERY_UNIQUE_ID_GENERATOR,
    CONF_ENABLE_ON_BOOT,
    CONF_ID,
    CONF_INTERNAL,
    CONF_LOG_TOPIC,
    CONF_MQTT_ID,
    CONF_PAYLOAD,
    CONF_QOS,
    CONF_REBOOT_TIMEOUT,
    CONF_RETAIN,
    CONF_SHUTDOWN_MESSAGE,
    CONF_SKIP_CERT_CN_CHECK,
    CONF_STATE_TOPIC,
    CONF_TOPIC,
    CONF_TOPIC_PREFIX,
    CONF_WILL_MESSAGE,
    PLATFORM_ESP32,
    PLATFORM_HOST,
)
from esphome.core import CORE, ID
from esphome.helpers import fnv1_hash

CODEOWNERS = ["@jethome-iot"]
DEPENDENCIES = ["mqtt"]
AUTO_LOAD = ["json", "switch_hold"]

CONF_MQTT_PARENT_ID = "mqtt_parent_id"
CONF_WAIT_FOR_CONNECTION = "wait_for_connection"
CONF_IDF_SEND_ASYNC = "idf_send_async"
CONF_MAX_PAYLOAD_SIZE = "max_payload_size"
CONF_TLS = "tls"
CONF_TRANSPORT = "transport"
# Each of the 31 events the client queues keeps room for the largest message it has carried
# (#367), and buffering 48 KiB aborted the device (#152).
MAX_INBOUND_PAYLOAD = 2048
# A QoS 0 PUBLISH around max_payload_size: type byte, 2-byte length, 2-byte topic length and a
# topic of up to 251 bytes. esp-mqtt splits a larger packet into several events (#367).
PUBLISH_OVERHEAD = 256
CONF_ESP32 = "esp32"
CONF_FRAMEWORK = "framework"
CONF_SDKCONFIG_OPTIONS = "sdkconfig_options"
CONF_MQTT = "mqtt"
CONF_DALLAS_SCAN = "dallas_scan"
CONF_SWITCH = "switch"

mqtt_config_ns = cg.esphome_ns.namespace("mqtt_config")
MqttConfig = mqtt_config_ns.class_("MqttConfig", cg.Component)
HoldAwareSwitch = mqtt_config_ns.class_("HoldAwareSwitch", mqtt.MQTTComponent)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MqttConfig),
            cv.GenerateID(CONF_MQTT_PARENT_ID): cv.use_id(mqtt.MQTTClientComponent),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32, PLATFORM_HOST]),  # host: the test suite
)

STATUS_MESSAGES = (CONF_BIRTH_MESSAGE, CONF_WILL_MESSAGE, CONF_SHUTDOWN_MESSAGE)
TLS_KEYS = (
    CONF_CERTIFICATE_AUTHORITY,
    CONF_CLIENT_CERTIFICATE,
    CONF_CLIENT_CERTIFICATE_KEY,
    CONF_VERIFY_SSL,
)
# Upstream turns TLS on for these when true, skip_cert_cn_check having a default of false.
TLS_FLAGS = (CONF_SKIP_CERT_CN_CHECK, CONF_TLS)


def _check_mqtt_block(conf):
    """Why the merged mqtt: block cannot carry device-set settings, or None. In table order."""
    if conf.get(CONF_BROKER) != "":
        return (
            "mqtt_config sets the broker on the device: leave 'broker: \"\"' in the "
            "mqtt: block"
        )
    if conf.get(CONF_ENABLE_ON_BOOT):
        return "mqtt_config starts the client once it has a broker: set 'enable_on_boot: false'"
    if conf[CONF_REBOOT_TIMEOUT].total_milliseconds != 0:
        return (
            "mqtt_config needs 'reboot_timeout: 0s': a mistyped broker would reboot the "
            "device every 15 minutes"
        )
    if not conf.get(CONF_CLEAN_SESSION):
        return (
            "set 'clean_session: true': a kept session leaves removed topics subscribed "
            "on the broker"
        )
    if conf.get(CONF_DISCOVERY) is not True:
        return (
            "mqtt_config switches Home Assistant discovery on the device: set "
            "'discovery: true'"
        )
    if not conf.get(CONF_DISCOVERY_RETAIN):
        return (
            "set 'discovery_retain: true': Home Assistant loses unretained entries when "
            "it restarts"
        )
    if str(conf.get(CONF_DISCOVERY_UNIQUE_ID_GENERATOR)) != "mac":
        return "set 'discovery_unique_id_generator: mac': legacy ids collide between devices"
    if conf.get(CONF_DISCOVER_IP):
        return "set 'discover_ip: false': the native API already announces the device"
    if conf.get(CONF_LOG_TOPIC):
        return (
            "set 'log_topic: null': the logger runs at debug level and every line would "
            "go to the broker"
        )
    if conf.get(CONF_WAIT_FOR_CONNECTION):
        return (
            "'wait_for_connection' would hold the boot until a broker nobody may have "
            "set answers"
        )
    # Only ESP32 has the key; the host builds the test suites.
    if CORE.is_esp32 and not conf.get(CONF_IDF_SEND_ASYNC):
        return (
            "set 'idf_send_async: true': a broker that stops reading would stall the loop, "
            "and the relays and Modbus with it, for up to 10 s a message"
        )
    if conf.get(CONF_MAX_PAYLOAD_SIZE, 0) > MAX_INBOUND_PAYLOAD:
        return (
            f"set 'max_payload_size' to {MAX_INBOUND_PAYLOAD} or less: each of the client's "
            "queued inbound events keeps room for the largest message it has carried"
        )
    if conf.get(CONF_TOPIC_PREFIX) != CORE.name:
        return "the topic prefix is set on the device: leave 'topic_prefix' out"
    # The default the dashboard shows is the client's own, which a compiled one would replace.
    if CONF_CLIENT_ID in conf:
        return "the client ID is set on the device: leave 'client_id' out"
    for key in STATUS_MESSAGES:
        # None or {} means no such message, which the device keeps.
        if (message := conf.get(key)) and message[CONF_TOPIC] != f"{CORE.name}/status":
            return (
                f"mqtt_config sends '{key}' to each device's '<topic prefix>/status': set "
                f"its 'topic' to '{CORE.name}/status' or leave the block out"
            )
    # The settings, the port's default 1883 among them, are for MQTT over a plain socket.
    if (transport := conf.get(CONF_TRANSPORT, "tcp")) != "tcp":
        return (
            f"mqtt_config has no WebSocket transport: remove 'transport: {transport}'"
        )
    for key in TLS_KEYS:
        if key in conf:
            return f"mqtt_config has no TLS yet: remove '{key}'"
    for key in TLS_FLAGS:
        if conf.get(key):
            return f"mqtt_config has no TLS yet: remove '{key}'"
    return None


def _check_mqtt_buffer(full):
    """Whether esp-mqtt's buffer holds a message of max_payload_size whole, header and topic too."""
    # The host builds the test suites and has no esp-mqtt.
    if not CORE.is_esp32:
        return None
    options = (
        full.get(CONF_ESP32, {}).get(CONF_FRAMEWORK, {}).get(CONF_SDKCONFIG_OPTIONS, {})
    )
    need = full[CONF_MQTT].get(CONF_MAX_PAYLOAD_SIZE, 0) + PUBLISH_OVERHEAD
    # ESPHome writes these into sdkconfig.h as given: only "y" and plain decimal build as meant (a
    # leading 0 reads as octal in C).
    size = str(options.get("CONFIG_MQTT_BUFFER_SIZE", ""))
    size = int(size) if re.fullmatch(r"[1-9][0-9]*", size) else 0
    if options.get("CONFIG_MQTT_USE_CUSTOM_CONFIG") != "y" or size < need:
        return (
            f"set 'CONFIG_MQTT_USE_CUSTOM_CONFIG: y' and 'CONFIG_MQTT_BUFFER_SIZE: \"{need}\"' or "
            "more: a message larger than esp-mqtt's buffer comes in as several inbound events, "
            "which a burst of retained messages overflows"
        )
    return None


def _final_validate(config):
    full = fv.full_config.get()
    # External: ESPHome would put mqtt_config's own path in front of a plain Invalid.
    if (fault := _check_mqtt_block(full[CONF_MQTT])) is not None:
        raise cv.FinalExternalInvalid(fault, path=[CONF_MQTT])
    if (fault := _check_mqtt_buffer(full)) is not None:
        raise cv.FinalExternalInvalid(
            fault, path=[CONF_ESP32, CONF_FRAMEWORK, CONF_SDKCONFIG_OPTIONS]
        )
    # App's component table is sized from the ids validation declared, before any to_code runs,
    # and drops a registration past it without a word: the HoldAwareSwitch each held switch
    # gets in to_code is declared here, or the last components registered never set up.
    for conf in held_switches(full):
        CORE.component_ids.add(held_switch_id(conf))
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def held_switches(config):
    """The switch configs whose MQTT component takes commands: every one upstream's would serve."""
    for conf in config.get(CONF_SWITCH) or []:
        if CONF_MQTT_ID not in conf:
            continue
        # Upstream's compute_is_internal_(): a custom state topic decides, then a custom command
        # topic, then the entity's own flag; an empty topic (`null`) hides it.
        if CONF_STATE_TOPIC in conf:
            served = bool(conf[CONF_STATE_TOPIC])
        elif CONF_COMMAND_TOPIC in conf:
            served = bool(conf[CONF_COMMAND_TOPIC])
        else:
            served = not conf.get(CONF_INTERNAL)
        if served:
            yield conf


def held_switch_id(conf):
    """The id of the HoldAwareSwitch that takes a switch's commands."""
    return f"{conf[CONF_MQTT_ID].id}_held"


def mqtt_entities(node):
    """(mqtt_id, entity id) of every entity that has an MQTT component, in config order."""
    if isinstance(node, dict):
        if isinstance(mqtt_id := node.get(CONF_MQTT_ID), ID) and isinstance(
            entity_id := node.get(CONF_ID), ID
        ):
            yield mqtt_id, entity_id
        for value in node.values():
            yield from mqtt_entities(value)
    elif isinstance(node, list):
        for value in node:
            yield from mqtt_entities(value)


async def to_code(config):
    cg.add_define("USE_MQTT_CONFIG")

    client = await cg.get_variable(config[CONF_MQTT_PARENT_ID])
    var = cg.new_Pvariable(config[CONF_ID], client)
    await cg.register_component(var, config)
    cg.add(var.set_preference_hash(fnv1_hash(config[CONF_ID].id)))

    mqtt_conf = CORE.config[CONF_MQTT]
    for key, setter in (
        (CONF_BIRTH_MESSAGE, var.set_birth_template),
        (CONF_WILL_MESSAGE, var.set_will_template),
        (CONF_SHUTDOWN_MESSAGE, var.set_shutdown_template),
    ):
        if message := mqtt_conf.get(key):
            cg.add(
                setter(message[CONF_PAYLOAD], message[CONF_QOS], message[CONF_RETAIN])
            )

    # Its own slot: the client's connection errors arrive only as log lines.
    if "logger" in CORE.config:
        logger.request_log_listener()

    # Hidden ones too: the C++ skips what the client keeps internal.
    entities = list(mqtt_entities(CORE.config))
    switches = list(held_switches(CORE.config))
    cg.add(var.reserve_entities(len(entities) + len(switches)))
    for mqtt_id, entity_id in entities:
        cg.add(
            var.add_entity(
                await cg.get_variable(mqtt_id), await cg.get_variable(entity_id)
            )
        )

    # A command to a switch a running thermostat holds is refused, as Modbus and the rules refuse
    # it. Upstream's component is final, so another takes its place, with the same options.
    for conf in switches:
        a_switch = await cg.get_variable(conf[CONF_ID])
        held_id = ID(held_switch_id(conf), is_declaration=True, type=HoldAwareSwitch)
        held = cg.new_Pvariable(held_id, a_switch)
        await mqtt.register_mqtt_component(held, conf)
        cg.add(
            var.hold_switch(await cg.get_variable(conf[CONF_MQTT_ID]), held, a_switch)
        )

    # Temp N are created at setup, with no MQTT component of their own.
    if (scan := CORE.config.get(CONF_DALLAS_SCAN)) is not None:
        temps = await cg.get_variable(scan[CONF_ID])
        cg.add(
            var.add_runtime_sensors(
                cg.RawExpression(f"[]() {{ return {temps}->sensors(); }}")
            )
        )
