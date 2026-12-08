import esphome.codegen as cg
from esphome.components import text_sensor, time
from esphome.components.time import DOMAIN as TIME_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_TIME_ID,
    DEVICE_CLASS_TIMESTAMP,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from . import (
    ALARM_SCHEMA,
    CONF_FIREANGEL_ID,
    DOMAIN,
    final_validate_alarm_entry,
    get_alarm,
)

DEPENDENCIES = [DOMAIN]

CONF_LAST_SEEN = "last_seen"

CONFIG_SCHEMA = ALARM_SCHEMA.extend(
    {
        # Any time source; it dates each frame heard from the alarm.
        cv.GenerateID(CONF_TIME_ID): cv.All(
            cv.requires_component(TIME_DOMAIN), cv.use_id(time.RealTimeClock)
        ),
        # A text sensor, not a sensor: a float state holds a Unix time only to 128 s.
        cv.Optional(CONF_LAST_SEEN): text_sensor.text_sensor_schema(
            device_class=DEVICE_CLASS_TIMESTAMP,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            icon="mdi:clock-check-outline",
        ),
    }
)

FINAL_VALIDATE_SCHEMA = final_validate_alarm_entry("text_sensor")


async def to_code(config: ConfigType) -> None:
    var = await get_alarm(config)
    sensors = text_sensor.sub_text_sensors(config)
    if await sensors(CONF_LAST_SEEN, var.set_last_seen_text_sensor) is not None:
        hub = await cg.get_variable(config[CONF_FIREANGEL_ID])
        await cg.add_variable(hub.set_time, config[CONF_TIME_ID])
        cg.add_define("USE_FIREANGEL_LAST_SEEN")
