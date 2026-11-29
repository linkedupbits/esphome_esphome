import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor
from esphome.const import DEVICE_CLASS_TIMESTAMP

from . import CONF_NISSAN_LEAF_OBD_ID, NissanLeafObd, register_field

DEPENDENCIES = ["nissan_leaf_obd"]

# Time of the last reply from the car (needs a time: component in the config to set the clock).
# The raw replies are the elm327_ble text sensor's raw_response.
CONF_LAST_UPDATE = "last_update"

TEXT_SENSORS = {
    "gear_position": text_sensor.text_sensor_schema(icon="mdi:car-shift-pattern"),
    "plug_state": text_sensor.text_sensor_schema(icon="mdi:ev-plug-type1"),
    "charge_mode": text_sensor.text_sensor_schema(icon="mdi:ev-station"),
}

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(CONF_NISSAN_LEAF_OBD_ID): cv.use_id(NissanLeafObd),
            cv.Optional(CONF_LAST_UPDATE): text_sensor.text_sensor_schema(
                icon="mdi:clock-check-outline", device_class=DEVICE_CLASS_TIMESTAMP
            ),
        }
    )
    .extend({cv.Optional(key): schema for key, schema in TEXT_SENSORS.items()})
)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_NISSAN_LEAF_OBD_ID])
    if conf := config.get(CONF_LAST_UPDATE):
        cg.add(hub.set_last_update_text_sensor(await text_sensor.new_text_sensor(conf)))
    for key in TEXT_SENSORS:
        if conf := config.get(key):
            await register_field(hub, key, "set_text_sensor", await text_sensor.new_text_sensor(conf))
