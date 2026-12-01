import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import DEVICE_CLASS_POWER

from . import CONF_NISSAN_LEAF_OBD_ID, NissanLeafObd, register_field

DEPENDENCIES = ["nissan_leaf_obd"]

BINARY_SENSORS = {
    "power_switch": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_POWER),
    "ac_on": binary_sensor.binary_sensor_schema(icon="mdi:air-conditioner"),
    "rear_heater": binary_sensor.binary_sensor_schema(icon="mdi:car-defrost-rear"),
    "eco_mode": binary_sensor.binary_sensor_schema(icon="mdi:leaf"),
    "e_pedal_mode": binary_sensor.binary_sensor_schema(icon="mdi:car-brake-parking"),
}

CONFIG_SCHEMA = cv.Schema(
    {cv.GenerateID(CONF_NISSAN_LEAF_OBD_ID): cv.use_id(NissanLeafObd)}
).extend({cv.Optional(key): schema for key, schema in BINARY_SENSORS.items()})


async def to_code(config):
    hub = await cg.get_variable(config[CONF_NISSAN_LEAF_OBD_ID])
    for key in BINARY_SENSORS:
        if conf := config.get(key):
            await register_field(
                hub,
                key,
                "set_binary_sensor",
                await binary_sensor.new_binary_sensor(conf),
            )
