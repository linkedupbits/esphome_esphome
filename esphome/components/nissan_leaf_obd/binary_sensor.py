import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_POWER
from esphome.types import ConfigType

from . import CONF_NISSAN_LEAF_OBD_ID, NissanLeafObd, request_field

DEPENDENCIES = ["nissan_leaf_obd"]

BINARY_SENSORS = {
    "power_switch": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_POWER),
    "ac_on": binary_sensor.binary_sensor_schema(icon="mdi:air-conditioner"),
    "e_pedal_mode": binary_sensor.binary_sensor_schema(icon="mdi:car-brake-parking"),
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_NISSAN_LEAF_OBD_ID): cv.use_id(NissanLeafObd),
        **{cv.Optional(key): schema for key, schema in BINARY_SENSORS.items()},
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_NISSAN_LEAF_OBD_ID])
    binary_sensors = binary_sensor.sub_binary_sensors(config)
    for key in BINARY_SENSORS:
        if (var := await binary_sensors(key, None)) is not None:
            cg.add(hub.set_binary_sensor(request_field(hub, key), var))
