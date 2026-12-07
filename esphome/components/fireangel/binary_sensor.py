import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_ID,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_PLUG,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_SAFETY,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_FIREANGEL_ID,
    DOMAIN,
    FireAngelComponent,
    fireangel_ns,
    request_alarm_slot,
)

DEPENDENCIES = [DOMAIN]

CONF_ALARM = "alarm"
CONF_BATTERY_LOW = "battery_low"
CONF_DOCKED = "docked"
CONF_FAULT = "fault"
CONF_RADIO_MODULE_BATTERY_LOW = "radio_module_battery_low"

FireAngelAlarm = fireangel_ns.class_("FireAngelAlarm")

_DIAGNOSTIC = binary_sensor.binary_sensor_schema(
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC, device_class=DEVICE_CLASS_BATTERY
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FireAngelAlarm),
        cv.GenerateID(CONF_FIREANGEL_ID): cv.use_id(FireAngelComponent),
        # The alarm's 24-bit WiSafe2 device id, as the hub logs it when it finds the alarm.
        cv.Required(CONF_ADDRESS): cv.hex_int_range(min=0, max=0xFFFFFF),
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


def _final_validate(config: ConfigType) -> ConfigType:
    entries = fv.platform_entries(
        domain="binary_sensor",
        platform=DOMAIN,
        match={
            CONF_FIREANGEL_ID: config[CONF_FIREANGEL_ID],
            CONF_ADDRESS: config[CONF_ADDRESS],
        },
    )
    if len(entries) > 1:
        raise cv.Invalid(
            f"Alarm 0x{config[CONF_ADDRESS]:06X} is listed more than once; "
            "put all of its entities in one entry",
            path=[CONF_ADDRESS],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_FIREANGEL_ID])
    var = cg.new_Pvariable(config[CONF_ID], config[CONF_ADDRESS])
    request_alarm_slot(str(hub))
    cg.add(hub.register_alarm(var))
    sensors = binary_sensor.sub_binary_sensors(config)
    await sensors(CONF_ALARM, var.set_alarm_binary_sensor)
    await sensors(CONF_BATTERY_LOW, var.set_battery_low_binary_sensor)
    await sensors(
        CONF_RADIO_MODULE_BATTERY_LOW, var.set_radio_module_battery_low_binary_sensor
    )
    await sensors(CONF_DOCKED, var.set_docked_binary_sensor)
    await sensors(CONF_FAULT, var.set_fault_binary_sensor)
