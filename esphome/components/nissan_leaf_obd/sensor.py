import esphome.codegen as cg
from esphome.components import sensor
from esphome.components.const import UNIT_AMPERE_HOUR
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_DISTANCE,
    DEVICE_CLASS_PRESSURE,
    DEVICE_CLASS_SPEED,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_KILOMETER,
    UNIT_KILOMETER_PER_HOUR,
    UNIT_KILOPASCAL,
    UNIT_MILLIVOLT,
    UNIT_PERCENT,
    UNIT_REVOLUTIONS_PER_MINUTE,
)
from esphome.types import ConfigType

from . import (
    BATTERY_CELLS,
    CONF_NISSAN_LEAF_OBD_ID,
    NissanLeafObd,
    request_field,
    request_query,
)

DEPENDENCIES = ["nissan_leaf_obd"]

CONF_ADAPTER_VOLTAGE = "adapter_voltage"

MODULE_KEYS = [f"module_{n}_voltage" for n in range(1, 25)]

_CURRENT = sensor.sensor_schema(kind=sensor.CURRENT, accuracy_decimals=2)
_POWER = sensor.sensor_schema(kind=sensor.POWER, accuracy_decimals=0)
_CELL_VOLTAGE = sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=3)
_PACK_TEMPERATURE = sensor.sensor_schema(kind=sensor.TEMPERATURE, accuracy_decimals=0)
_TYRE_PRESSURE = sensor.sensor_schema(
    unit_of_measurement=UNIT_KILOPASCAL,
    accuracy_decimals=0,
    device_class=DEVICE_CLASS_PRESSURE,
    state_class=STATE_CLASS_MEASUREMENT,
)


def _count(icon: str, state_class: str = STATE_CLASS_MEASUREMENT) -> cv.Schema:
    return sensor.sensor_schema(
        icon=icon,
        accuracy_decimals=0,
        state_class=state_class,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    )


SENSORS = {
    # Battery controller
    "state_of_charge": sensor.sensor_schema(kind=sensor.BATTERY, accuracy_decimals=2),
    "battery_health": sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        icon="mdi:battery-heart-variant",
        accuracy_decimals=2,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    "battery_capacity": sensor.sensor_schema(
        unit_of_measurement=UNIT_AMPERE_HOUR,
        icon="mdi:battery-high",
        accuracy_decimals=2,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    "battery_voltage": sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=2),
    "battery_current_1": _CURRENT,
    "battery_current_2": _CURRENT,
    "cell_voltage_min": _CELL_VOLTAGE,
    "cell_voltage_max": _CELL_VOLTAGE,
    "cell_voltage_average": _CELL_VOLTAGE,
    "cell_voltage_spread": sensor.sensor_schema(
        unit_of_measurement=UNIT_MILLIVOLT,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_VOLTAGE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    "cell_min_number": _count("mdi:battery-arrow-down"),
    "cell_max_number": _count("mdi:battery-arrow-up"),
    "balancing_cells": _count("mdi:scale-balance"),
    "pack_temperature_1": _PACK_TEMPERATURE,
    "pack_temperature_2": _PACK_TEMPERATURE,
    "pack_temperature_3": _PACK_TEMPERATURE,
    "pack_temperature_4": _PACK_TEMPERATURE,
    # Vehicle control module
    "bat_12v_voltage": sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=2),
    "bat_12v_current": _CURRENT,
    "quick_charges": _count("mdi:ev-plug-chademo", STATE_CLASS_TOTAL_INCREASING),
    "l1_l2_charges": _count("mdi:ev-plug-type1", STATE_CLASS_TOTAL_INCREASING),
    "ambient_temperature": sensor.sensor_schema(kind=sensor.TEMPERATURE),
    "estimated_ac_power": _POWER,
    "estimated_ptc_power": _POWER,
    "aux_power": _POWER,
    "ac_power": _POWER,
    "rpm": sensor.sensor_schema(
        unit_of_measurement=UNIT_REVOLUTIONS_PER_MINUTE,
        icon="mdi:engine",
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    "obc_out_power": _POWER,
    "motor_power": _POWER,
    "speed": sensor.sensor_schema(
        unit_of_measurement=UNIT_KILOMETER_PER_HOUR,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_SPEED,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    # Instrument cluster
    "odometer": sensor.sensor_schema(
        unit_of_measurement=UNIT_KILOMETER,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DISTANCE,
        state_class=STATE_CLASS_TOTAL_INCREASING,
    ),
    "tyre_pressure_front_right": _TYRE_PRESSURE,
    "tyre_pressure_front_left": _TYRE_PRESSURE,
    "tyre_pressure_rear_right": _TYRE_PRESSURE,
    "tyre_pressure_rear_left": _TYRE_PRESSURE,
}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_NISSAN_LEAF_OBD_ID): cv.use_id(NissanLeafObd),
        # The 12 V battery as the adapter measures it, also while the car is parked
        cv.Optional(CONF_ADAPTER_VOLTAGE): sensor.sensor_schema(
            kind=sensor.VOLTAGE,
            accuracy_decimals=1,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        **{cv.Optional(key): schema for key, schema in SENSORS.items()},
        **{
            cv.Optional(key): sensor.sensor_schema(
                kind=sensor.VOLTAGE,
                accuracy_decimals=3,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            )
            for key in MODULE_KEYS
        },
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_NISSAN_LEAF_OBD_ID])
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_ADAPTER_VOLTAGE, hub.set_adapter_voltage_sensor)
    for key in SENSORS:
        if (var := await sensors(key, None)) is not None:
            cg.add(hub.set_sensor(request_field(hub, key), var))
    for i, key in enumerate(MODULE_KEYS):
        if (var := await sensors(key, None)) is not None:
            cg.add(hub.set_module_voltage_sensor(i, var))
    if any(key in config for key in MODULE_KEYS):
        request_query(hub, BATTERY_CELLS)
