import esphome.codegen as cg
from esphome.components.elm327_ble import CONF_ELM327_BLE_ID, Elm327Ble
import esphome.config_validation as cv
from esphome.const import CONF_ID

AUTO_LOAD = ["text_sensor", "sensor", "binary_sensor"]
DEPENDENCIES = ["elm327_ble"]
DOMAIN = "nissan_leaf_obd"

CONF_RESTORE_VALUES = "restore_values"
CONF_NISSAN_LEAF_OBD_ID = "nissan_leaf_obd_id"

nissan_leaf_obd_ns = cg.esphome_ns.namespace("nissan_leaf_obd")
NissanLeafObd = nissan_leaf_obd_ns.class_("NissanLeafObd", cg.Component)
Field = nissan_leaf_obd_ns.enum("Field", is_class=True)

# ECUs (request -> response CAN id). Offsets/scaling of every field below follow
# pbutterworth/py-nissan-leaf-obd-ble (commands.py / decoders.py).
LBC = (0x79B, 0x7BB)  # Li-ion battery controller
VCM = (0x797, 0x79A)  # vehicle control module
METER = (0x743, 0x763)  # instrument cluster

# The reference sends this to the VCM first: if it gets no answer the car is asleep and the
# other VCM reads are skipped. UDS DiagnosticSessionControl, session 0xC0.
VCM_SESSION = ("vcm_session", *VCM, "10C0")

# key -> (C++ Field enumerator, ecu, service). Service "2101" is the LBC group-1 read; the
# others are UDS ReadDataByIdentifier ("22" + PID).
FIELDS = {
    # LBC "2101"
    "state_of_charge": ("SOC", LBC, "2101"),
    "battery_health": ("SOH", LBC, "2101"),
    "battery_capacity": ("CAPACITY", LBC, "2101"),
    "battery_voltage": ("HV_VOLTAGE", LBC, "2101"),
    "battery_current_1": ("HV_CURRENT_1", LBC, "2101"),
    "battery_current_2": ("HV_CURRENT_2", LBC, "2101"),
    # VCM
    "bat_12v_voltage": ("BAT12_VOLTAGE", VCM, "221103"),
    "bat_12v_current": ("BAT12_CURRENT", VCM, "221183"),
    "quick_charges": ("QUICK_CHARGES", VCM, "221203"),
    "l1_l2_charges": ("L1L2_CHARGES", VCM, "221205"),
    "ambient_temperature": ("AMBIENT", VCM, "22115D"),
    "estimated_ac_power": ("EST_AC_POWER", VCM, "221261"),
    "estimated_ptc_power": ("EST_PTC_POWER", VCM, "221262"),
    "aux_power": ("AUX_POWER", VCM, "221152"),
    "ac_power": ("AC_POWER", VCM, "221151"),
    "rpm": ("RPM", VCM, "221255"),
    "obc_out_power": ("OBC_POWER", VCM, "221236"),
    "motor_power": ("MOTOR_POWER", VCM, "221146"),
    "speed": ("SPEED", VCM, "22121A"),
    "gear_position": ("GEAR", VCM, "221156"),
    "plug_state": ("PLUG", VCM, "221234"),
    "charge_mode": ("CHARGE_MODE", VCM, "22114E"),
    "power_switch": ("POWER_SWITCH", VCM, "221304"),
    "ac_on": ("AC_ON", VCM, "221106"),
    "rear_heater": ("REAR_HEATER", VCM, "22110F"),
    "eco_mode": ("ECO", VCM, "221318"),
    "e_pedal_mode": ("E_PEDAL", VCM, "22131A"),
    # LBC "2102" cell voltages, "2104" temperatures, "2106" balancing shunts
    "cell_voltage_min": ("CELL_V_MIN", LBC, "2102"),
    "cell_voltage_max": ("CELL_V_MAX", LBC, "2102"),
    "cell_voltage_average": ("CELL_V_AVG", LBC, "2102"),
    "cell_voltage_spread": ("CELL_V_SPREAD", LBC, "2102"),
    "cell_min_number": ("CELL_MIN_NUM", LBC, "2102"),
    "cell_max_number": ("CELL_MAX_NUM", LBC, "2102"),
    "balancing_cells": ("BALANCING", LBC, "2106"),
    "pack_temperature_1": ("PACK_TEMP_1", LBC, "2104"),
    "pack_temperature_2": ("PACK_TEMP_2", LBC, "2104"),
    "pack_temperature_3": ("PACK_TEMP_3", LBC, "2104"),
    "pack_temperature_4": ("PACK_TEMP_4", LBC, "2104"),
    **{f"module_{m}_voltage": (f"MODULE_{m}", LBC, "2102") for m in range(1, 25)},
    # Meter
    "odometer": ("ODOMETER", METER, "220E01"),
    "range_remaining": ("RANGE", METER, "220E24"),
    "tyre_pressure_front_right": ("TP_FR", METER, "220E25"),
    "tyre_pressure_front_left": ("TP_FL", METER, "220E26"),
    "tyre_pressure_rear_right": ("TP_RR", METER, "220E27"),
    "tyre_pressure_rear_left": ("TP_RL", METER, "220E28"),
}


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(NissanLeafObd),
        # The elm327_ble adapter to send the queries through (it also sets the poll interval).
        cv.GenerateID(CONF_ELM327_BLE_ID): cv.use_id(Elm327Ble),
        # Publish the last saved values at boot (kept in flash).
        cv.Optional(CONF_RESTORE_VALUES, default=True): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    # The adapter goes in the constructor, so it is set before any platform adds a query.
    elm = await cg.get_variable(config[CONF_ELM327_BLE_ID])
    var = cg.new_Pvariable(config[CONF_ID], elm)
    await cg.register_component(var, config)
    cg.add(var.set_restore_values(config[CONF_RESTORE_VALUES]))


async def register_field(hub, key, setter, entity):
    """Attach an entity to a field and make sure its query is polled (deduplicated in C++)."""
    enum_name, (req, resp), service = FIELDS[key]
    if (req, resp) == VCM:
        name, s_req, s_resp, s_service = VCM_SESSION
        cg.add(hub.add_query(name, s_req, s_resp, s_service, True))
    cg.add(hub.add_query(f"{req:03X}_{service}", req, resp, service, False))
    cg.add(getattr(hub, setter)(getattr(Field, enum_name), entity))
