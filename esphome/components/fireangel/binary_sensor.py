from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_PLUG,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_SAFETY,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from . import ALARM_SCHEMA, DOMAIN, final_validate_alarm_entry, get_alarm

DEPENDENCIES = [DOMAIN]

CONF_ALARM = "alarm"
CONF_BATTERY_LOW = "battery_low"
CONF_DOCKED = "docked"
CONF_FAULT = "fault"
CONF_RADIO_MODULE_BATTERY_LOW = "radio_module_battery_low"

_DIAGNOSTIC = binary_sensor.binary_sensor_schema(
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC, device_class=DEVICE_CLASS_BATTERY
)

CONFIG_SCHEMA = ALARM_SCHEMA.extend(
    {
        # Set device_class to smoke, heat or carbon_monoxide to match the alarm.
        cv.Optional(CONF_ALARM): binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_SAFETY
        ),
        cv.Optional(CONF_BATTERY_LOW): _DIAGNOSTIC,
        cv.Optional(CONF_RADIO_MODULE_BATTERY_LOW): _DIAGNOSTIC,
        cv.Optional(CONF_DOCKED): binary_sensor.binary_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC, device_class=DEVICE_CLASS_PLUG
        ),
        cv.Optional(CONF_FAULT): binary_sensor.binary_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            device_class=DEVICE_CLASS_PROBLEM,
        ),
    }
)

FINAL_VALIDATE_SCHEMA = final_validate_alarm_entry("binary_sensor")


async def to_code(config: ConfigType) -> None:
    var = await get_alarm(config)
    sensors = binary_sensor.sub_binary_sensors(config)
    await sensors(CONF_ALARM, var.set_alarm_binary_sensor)
    await sensors(CONF_BATTERY_LOW, var.set_battery_low_binary_sensor)
    await sensors(
        CONF_RADIO_MODULE_BATTERY_LOW, var.set_radio_module_battery_low_binary_sensor
    )
    await sensors(CONF_DOCKED, var.set_docked_binary_sensor)
    await sensors(CONF_FAULT, var.set_fault_binary_sensor)
