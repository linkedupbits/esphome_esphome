import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC
from esphome.types import ConfigType

from . import CONF_ELM327_BLE_ID, HUB_CHILD_SCHEMA

DEPENDENCIES = ["elm327_ble"]

# "<query name>=<hex reply>" of every positive reply (for capturing new fields).
CONF_RAW_RESPONSE = "raw_response"

CONFIG_SCHEMA = HUB_CHILD_SCHEMA.extend(
    {
        cv.Optional(CONF_RAW_RESPONSE): text_sensor.text_sensor_schema(
            icon="mdi:code-braces", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_ELM327_BLE_ID])
    await text_sensor.sub_text_sensors(config, hub=hub).each(CONF_RAW_RESPONSE)
