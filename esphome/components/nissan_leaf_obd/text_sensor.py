import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_TIMESTAMP
from esphome.types import ConfigType

from . import CONF_NISSAN_LEAF_OBD_ID, NissanLeafObd, request_field

DEPENDENCIES = ["nissan_leaf_obd"]

CONF_LAST_UPDATE = "last_update"

TEXT_SENSORS = {
    "gear_position": text_sensor.text_sensor_schema(icon="mdi:car-shift-pattern"),
    "plug_state": text_sensor.text_sensor_schema(icon="mdi:ev-plug-type1"),
    "charge_mode": text_sensor.text_sensor_schema(icon="mdi:ev-station"),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_NISSAN_LEAF_OBD_ID): cv.use_id(NissanLeafObd),
        # When the car last answered
        cv.Optional(CONF_LAST_UPDATE): cv.All(
            cv.requires_component("time"),
            text_sensor.text_sensor_schema(
                icon="mdi:clock-check-outline", device_class=DEVICE_CLASS_TIMESTAMP
            ),
        ),
        **{cv.Optional(key): schema for key, schema in TEXT_SENSORS.items()},
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_NISSAN_LEAF_OBD_ID])
    text_sensors = text_sensor.sub_text_sensors(config)
    await text_sensors(CONF_LAST_UPDATE, hub.set_last_update_text_sensor)
    for key in TEXT_SENSORS:
        if (var := await text_sensors(key, None)) is not None:
            cg.add(hub.set_text_sensor(request_field(hub, key), var))
