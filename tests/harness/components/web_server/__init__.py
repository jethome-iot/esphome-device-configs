"""Host stand-in for upstream's web_server, which builds for ESP platforms only.

No page and no event stream: only what the components under test ask of it. web_device_dashboard
depends on it for the entity REST API its page calls, and the `auth:` block decides the defines
and the compiled-in credentials web_auth replaces. The sorting groups and the per-entity sorting
block are upstream's, and the server keeps the sorting it is handed as upstream's does, so a case
can read back what a component that creates entities at boot gave each one.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import web_server_base
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID
from esphome.const import (
    CONF_AUTH,
    CONF_ID,
    CONF_NAME,
    CONF_PASSWORD,
    CONF_SORTING_GROUP_ID,
    CONF_SORTING_WEIGHT,
    CONF_TYPE,
    CONF_USERNAME,
    CONF_WEB_SERVER_ID,
)

# Upstream's, which components extend their own schema with for a sorting block.
from esphome.core.entity_helpers import WEBSERVER_SORTING_SCHEMA  # noqa: F401

# As upstream's: the dashboard builds its answers with json::build_json.
AUTO_LOAD = ["json"]

AUTH_TYPE_BASIC = "basic"
AUTH_TYPE_DIGEST = "digest"

CONF_SORTING_GROUPS = "sorting_groups"

web_server_ns = cg.esphome_ns.namespace("web_server")
WebServer = web_server_ns.class_("WebServer", cg.Component)

# Upstream's, without the `version: 3` it asks for: the stand-in has no page versions.
SORTING_GROUP_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.declare_id(cg.int_),
        cv.Required(CONF_NAME): cv.string,
        cv.Optional(CONF_SORTING_WEIGHT): cv.float_,
    }
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(WebServer),
        cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(
            web_server_base.WebServerBase
        ),
        cv.Optional(CONF_AUTH): cv.Schema(
            {
                cv.Required(CONF_USERNAME): cv.All(cv.string_strict, cv.Length(min=1)),
                cv.Required(CONF_PASSWORD): cv.All(cv.string_strict, cv.Length(min=1)),
                cv.Optional(CONF_TYPE, default=AUTH_TYPE_DIGEST): cv.one_of(
                    AUTH_TYPE_BASIC, AUTH_TYPE_DIGEST, lower=True
                ),
            }
        ),
        cv.Optional(CONF_SORTING_GROUPS): cv.ensure_list(SORTING_GROUP_SCHEMA),
    }
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    # As upstream's add_sorting_groups(): a group is known by the hash of its id.
    if (groups := config.get(CONF_SORTING_GROUPS)) is not None:
        cg.add_define("USE_WEBSERVER_SORTING")
        for group in groups:
            cg.add(
                var.add_sorting_group(
                    hash(group[CONF_ID]),
                    group[CONF_NAME],
                    group.get(CONF_SORTING_WEIGHT, 50),
                )
            )
    if (auth := config.get(CONF_AUTH)) is None:
        return
    # Upstream's ESP32 and digest path: the pair goes in as two pointers to generated
    # literals, which is the one web_auth overrides.
    cg.add_define("USE_WEBSERVER_AUTH")
    if auth[CONF_TYPE] == AUTH_TYPE_DIGEST:
        cg.add_define("USE_WEBSERVER_AUTH_DIGEST")
    paren = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
    cg.add(paren.set_auth_username(auth[CONF_USERNAME]))
    cg.add(paren.set_auth_password(auth[CONF_PASSWORD]))


# Upstream's, for an entity declared with a sorting block.
async def add_entity_config(entity, config):
    web_server = await cg.get_variable(config[CONF_WEB_SERVER_ID])
    cg.add_define("USE_WEBSERVER_SORTING")
    cg.add(
        web_server.add_entity_config(
            entity,
            config.get(CONF_SORTING_WEIGHT, 50),
            hash(config.get(CONF_SORTING_GROUP_ID)),
        )
    )
