import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_ELM327_BLE_ID, Elm327Ble

DEPENDENCIES = ["elm327_ble"]

# "<query name>=<hex reply>" of every positive reply (for capturing new fields).
CONF_RAW_RESPONSE = "raw_response"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ELM327_BLE_ID): cv.use_id(Elm327Ble),
        cv.Optional(CONF_RAW_RESPONSE): text_sensor.text_sensor_schema(
            icon="mdi:code-braces", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
    }
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_ELM327_BLE_ID])
    if conf := config.get(CONF_RAW_RESPONSE):
        cg.add(hub.set_raw_text_sensor(await text_sensor.new_text_sensor(conf)))
