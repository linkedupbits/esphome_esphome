from dataclasses import dataclass, field

from esphome import automation
import esphome.codegen as cg
from esphome.components import ble_client, elm327
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import core_data_accessor
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

AUTO_LOAD = ["binary_sensor", "sensor", "text_sensor"]
CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["elm327"]
DOMAIN = "nissan_leaf_obd"

CONF_ACTIVE_VOLTAGE = "active_voltage"
CONF_NISSAN_LEAF_OBD_ID = "nissan_leaf_obd_id"
CONF_PARKED_CHECK_INTERVAL = "parked_check_interval"
CONF_RESTORE_VALUES = "restore_values"
CONF_RETURN_AFTER = "return_after"

nissan_leaf_obd_ns = cg.esphome_ns.namespace("nissan_leaf_obd")
NissanLeafObd = nissan_leaf_obd_ns.class_("NissanLeafObd", cg.PollingComponent)
Field = nissan_leaf_obd_ns.enum("Field", is_class=True)


@dataclass(frozen=True)
class Query:
    """A request to one of the car's control units, named by its CAN ids."""

    request_id: int
    response_id: int
    service: str
    gate: bool = False


def _battery(service: str) -> Query:
    return Query(0x79B, 0x7BB, service)


def _vehicle(service: str) -> Query:
    return Query(0x797, 0x79A, service)


def _meter(service: str) -> Query:
    return Query(0x743, 0x763, service)


# Opens a diagnostic session with the vehicle control module. Without an answer the car is asleep, and the other
# requests to that module are skipped.
VEHICLE_SESSION = Query(0x797, 0x79A, "10C0", gate=True)

BATTERY_CELLS = _battery("2102")

# Services and scaling (see also nissan_leaf_obd.cpp): github.com/pbutterworth/py-nissan-leaf-obd-ble
FIELDS = {
    "state_of_charge": (Field.FIELD_SOC, _battery("2101")),
    "battery_health": (Field.FIELD_SOH, _battery("2101")),
    "battery_capacity": (Field.FIELD_CAPACITY, _battery("2101")),
    "battery_voltage": (Field.FIELD_HV_VOLTAGE, _battery("2101")),
    "battery_current_1": (Field.FIELD_HV_CURRENT_1, _battery("2101")),
    "battery_current_2": (Field.FIELD_HV_CURRENT_2, _battery("2101")),
    "cell_voltage_min": (Field.FIELD_CELL_MIN, BATTERY_CELLS),
    "cell_voltage_max": (Field.FIELD_CELL_MAX, BATTERY_CELLS),
    "cell_voltage_average": (Field.FIELD_CELL_AVERAGE, BATTERY_CELLS),
    "cell_voltage_spread": (Field.FIELD_CELL_SPREAD, BATTERY_CELLS),
    "cell_min_number": (Field.FIELD_CELL_MIN_NUMBER, BATTERY_CELLS),
    "cell_max_number": (Field.FIELD_CELL_MAX_NUMBER, BATTERY_CELLS),
    "pack_temperature_1": (Field.FIELD_PACK_TEMP_1, _battery("2104")),
    "pack_temperature_2": (Field.FIELD_PACK_TEMP_2, _battery("2104")),
    "pack_temperature_3": (Field.FIELD_PACK_TEMP_3, _battery("2104")),
    "pack_temperature_4": (Field.FIELD_PACK_TEMP_4, _battery("2104")),
    "balancing_cells": (Field.FIELD_BALANCING, _battery("2106")),
    "bat_12v_voltage": (Field.FIELD_BAT12_VOLTAGE, _vehicle("221103")),
    "bat_12v_current": (Field.FIELD_BAT12_CURRENT, _vehicle("221183")),
    "quick_charges": (Field.FIELD_QUICK_CHARGES, _vehicle("221203")),
    "l1_l2_charges": (Field.FIELD_L1_L2_CHARGES, _vehicle("221205")),
    "ambient_temperature": (Field.FIELD_AMBIENT, _vehicle("22115D")),
    "estimated_ac_power": (Field.FIELD_ESTIMATED_AC_POWER, _vehicle("221261")),
    "estimated_ptc_power": (Field.FIELD_ESTIMATED_PTC_POWER, _vehicle("221262")),
    "aux_power": (Field.FIELD_AUX_POWER, _vehicle("221152")),
    "ac_power": (Field.FIELD_AC_POWER, _vehicle("221151")),
    "rpm": (Field.FIELD_RPM, _vehicle("221255")),
    "obc_out_power": (Field.FIELD_OBC_POWER, _vehicle("221236")),
    "motor_power": (Field.FIELD_MOTOR_POWER, _vehicle("221146")),
    "speed": (Field.FIELD_SPEED, _vehicle("22121A")),
    "gear_position": (Field.FIELD_GEAR, _vehicle("221156")),
    "plug_state": (Field.FIELD_PLUG, _vehicle("221234")),
    "charge_mode": (Field.FIELD_CHARGE_MODE, _vehicle("22114E")),
    "power_switch": (Field.FIELD_POWER_SWITCH, _vehicle("221304")),
    "ac_on": (Field.FIELD_AC_ON, _vehicle("221106")),
    "e_pedal_mode": (Field.FIELD_E_PEDAL, _vehicle("22131A")),
    "odometer": (Field.FIELD_ODOMETER, _meter("220E01")),
    "tyre_pressure_front_right": (Field.FIELD_TYRE_FR, _meter("220E25")),
    "tyre_pressure_front_left": (Field.FIELD_TYRE_FL, _meter("220E26")),
    "tyre_pressure_rear_right": (Field.FIELD_TYRE_RR, _meter("220E27")),
    "tyre_pressure_rear_left": (Field.FIELD_TYRE_RL, _meter("220E28")),
}


@dataclass
class NissanLeafObdData:
    elm: MockObj | None = None
    queries: set[Query] = field(default_factory=set)


_get_data = core_data_accessor(DOMAIN, NissanLeafObdData)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(NissanLeafObd),
            cv.GenerateID(elm327.CONF_ELM327_ID): cv.use_id(elm327.Elm327),
            # Disconnected while the car is parked, so that the adapter does not stay awake
            cv.Optional(ble_client.CONF_BLE_CLIENT_ID): cv.use_id(ble_client.BLEClient),
            # From this supply voltage at the adapter the 12 V battery is being charged: the car is on or charging
            cv.Optional(CONF_ACTIVE_VOLTAGE, default="12.9V"): cv.All(
                cv.voltage, cv.float_range(min=12.0, max=15.0)
            ),
            # How often to read that voltage while the car is parked
            cv.Optional(CONF_PARKED_CHECK_INTERVAL, default="10min"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(minutes=1)),
            ),
            # Poll once when the adapter is reached again after this long: the car came back. 0s turns it off
            cv.Optional(
                CONF_RETURN_AFTER, default="15min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_RESTORE_VALUES, default=True): cv.boolean,
        }
    )
    # While the car is on or charging
    .extend(cv.polling_component_schema("60s"))
)


automation.register_apply_action(
    "nissan_leaf_obd.poll",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(NissanLeafObd)}),
    automation.ApplyCall("poll_now()"),
)


def request_query(hub: MockObj, query: Query) -> None:
    """Send query on every poll; asking for the same one again changes nothing."""
    data = _get_data()
    if query in data.queries:
        return
    data.queries.add(query)
    elm327.request_query_slots(data.elm, 1)
    name = f"{query.request_id:03X}_{query.service}"
    cg.add(
        hub.add_query(
            name, query.request_id, query.response_id, query.service, query.gate
        )
    )


def request_field(hub: MockObj, key: str) -> MockObj:
    """Poll what the field called key is decoded from and return its C++ name."""
    enumerator, query = FIELDS[key]
    if query.request_id == VEHICLE_SESSION.request_id:
        request_query(hub, VEHICLE_SESSION)
    request_query(hub, query)
    return enumerator


async def to_code(config: ConfigType) -> None:
    elm = await cg.get_variable(config[elm327.CONF_ELM327_ID])
    var = cg.new_Pvariable(config[CONF_ID], elm)
    await cg.register_component(var, config)
    _get_data().elm = elm
    elm327.request_result_listener(elm)
    elm327.request_cycle_end_listener(elm)
    elm327.request_disconnect_listener(elm)
    if await cg.add_variable(
        var.set_ble_client, config.get(ble_client.CONF_BLE_CLIENT_ID)
    ):
        cg.add_define("USE_NISSAN_LEAF_OBD_BLE_CLIENT")
    if config[CONF_RESTORE_VALUES]:
        cg.add_define("USE_NISSAN_LEAF_OBD_PREFERENCES")
    cg.add(var.set_active_voltage(config[CONF_ACTIVE_VOLTAGE]))
    cg.add(var.set_parked_check_interval(config[CONF_PARKED_CHECK_INTERVAL]))
    cg.add(var.set_return_after(config[CONF_RETURN_AFTER]))
    # Polled with or without entities: they tell whether the car is in use
    for key in ("power_switch", "charge_mode"):
        request_field(var, key)
