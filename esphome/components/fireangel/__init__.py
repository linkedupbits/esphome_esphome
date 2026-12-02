import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@linkedupbits"]
DOMAIN = "fireangel"

fireangel_ns = cg.esphome_ns.namespace("fireangel")
FireAngelComponent = fireangel_ns.class_("FireAngelComponent", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FireAngelComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
