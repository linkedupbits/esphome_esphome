import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_DISTANCE,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_PRESSURE,
    DEVICE_CLASS_SPEED,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_AMPERE,
    UNIT_CELSIUS,
    UNIT_KILOMETER,
    UNIT_KILOMETER_PER_HOUR,
    UNIT_KILOPASCAL,
    UNIT_MILLIVOLT,
    UNIT_PERCENT,
    UNIT_VOLT,
    UNIT_WATT,
)

from . import CONF_NISSAN_LEAF_OBD_ID, NissanLeafObd, register_field

DEPENDENCIES = ["nissan_leaf_obd"]

UNIT_AMPERE_HOURS = "Ah"
UNIT_RPM = "rpm"


def _s(
    unit,
    decimals,
    device_class=None,
    icon=None,
    state_class=STATE_CLASS_MEASUREMENT,
    category=None,
):
    kw = {"accuracy_decimals": decimals, "state_class": state_class}
    if unit:
        kw["unit_of_measurement"] = unit
    if device_class:
        kw["device_class"] = device_class
    if icon:
        kw["icon"] = icon
    if category:
        kw["entity_category"] = category
    return sensor.sensor_schema(**kw)


def _power():
    return _s(UNIT_WATT, 0, DEVICE_CLASS_POWER)


def _tyre():
    return _s(UNIT_KILOPASCAL, 0, DEVICE_CLASS_PRESSURE)


def _count(icon):
    return _s(
        None,
        0,
        icon=icon,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        category=ENTITY_CATEGORY_DIAGNOSTIC,
    )


SENSORS = {
    # Battery controller (LBC)
    "state_of_charge": _s(UNIT_PERCENT, 2, DEVICE_CLASS_BATTERY),
    "battery_health": _s(UNIT_PERCENT, 2, icon="mdi:battery-heart-variant"),
    "battery_capacity": _s(UNIT_AMPERE_HOURS, 2, icon="mdi:battery-high"),
    "battery_voltage": _s(UNIT_VOLT, 2, DEVICE_CLASS_VOLTAGE),
    "battery_current_1": _s(UNIT_AMPERE, 2, DEVICE_CLASS_CURRENT),
    "battery_current_2": _s(UNIT_AMPERE, 2, DEVICE_CLASS_CURRENT),
    # LBC cell voltages / temperatures / balancing (momentary, never saved)
    "cell_voltage_min": _s(UNIT_VOLT, 3, DEVICE_CLASS_VOLTAGE),
    "cell_voltage_max": _s(UNIT_VOLT, 3, DEVICE_CLASS_VOLTAGE),
    "cell_voltage_average": _s(UNIT_VOLT, 3, DEVICE_CLASS_VOLTAGE),
    "cell_voltage_spread": _s(UNIT_MILLIVOLT, 0, DEVICE_CLASS_VOLTAGE),
    "cell_min_number": _s(
        None, 0, icon="mdi:battery-arrow-down", category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
    "cell_max_number": _s(
        None, 0, icon="mdi:battery-arrow-up", category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
    "balancing_cells": _s(None, 0, icon="mdi:scale-balance"),
    **{
        f"pack_temperature_{k}": _s(UNIT_CELSIUS, 0, DEVICE_CLASS_TEMPERATURE)
        for k in range(1, 5)
    },
    **{
        f"module_{m}_voltage": _s(
            UNIT_VOLT, 3, DEVICE_CLASS_VOLTAGE, category=ENTITY_CATEGORY_DIAGNOSTIC
        )
        for m in range(1, 25)
    },
    # Vehicle control module (VCM)
    "bat_12v_voltage": _s(UNIT_VOLT, 2, DEVICE_CLASS_VOLTAGE),
    "bat_12v_current": _s(UNIT_AMPERE, 2, DEVICE_CLASS_CURRENT),
    "quick_charges": _count("mdi:ev-plug-chademo"),
    "l1_l2_charges": _count("mdi:ev-plug-type1"),
    "ambient_temperature": _s(UNIT_CELSIUS, 1, DEVICE_CLASS_TEMPERATURE),
    "estimated_ac_power": _power(),
    "estimated_ptc_power": _power(),
    "aux_power": _power(),
    "ac_power": _power(),
    "rpm": _s(UNIT_RPM, 0, icon="mdi:engine"),
    "obc_out_power": _power(),
    "motor_power": _power(),
    "speed": _s(UNIT_KILOMETER_PER_HOUR, 1, DEVICE_CLASS_SPEED),
    # Instrument cluster (meter)
    "odometer": _s(
        UNIT_KILOMETER,
        0,
        DEVICE_CLASS_DISTANCE,
        state_class=STATE_CLASS_TOTAL_INCREASING,
    ),
    "range_remaining": _s(UNIT_KILOMETER, 1, DEVICE_CLASS_DISTANCE),
    "tyre_pressure_front_right": _tyre(),
    "tyre_pressure_front_left": _tyre(),
    "tyre_pressure_rear_right": _tyre(),
    "tyre_pressure_rear_left": _tyre(),
}

CONFIG_SCHEMA = cv.Schema(
    {cv.GenerateID(CONF_NISSAN_LEAF_OBD_ID): cv.use_id(NissanLeafObd)}
).extend({cv.Optional(key): schema for key, schema in SENSORS.items()})


async def to_code(config):
    hub = await cg.get_variable(config[CONF_NISSAN_LEAF_OBD_ID])
    for key in SENSORS:
        if conf := config.get(key):
            sens = await sensor.new_sensor(conf)
            await register_field(hub, key, "set_sensor", sens)
