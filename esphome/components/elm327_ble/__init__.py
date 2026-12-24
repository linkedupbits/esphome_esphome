import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import ble_client
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHARACTERISTIC_UUID,
    CONF_ID,
    CONF_NAME,
    CONF_SERVICE,
    CONF_SERVICE_UUID,
)
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["esp32", "ble_client"]
DOMAIN = "elm327_ble"

CONF_ELM327_BLE_ID = "elm327_ble_id"
CONF_QUERIES = "queries"
CONF_REQUEST_ID = "request_id"
CONF_RESPONSE_ID = "response_id"
CONF_COMMAND_TIMEOUT = "command_timeout"

elm327_ble_ns = cg.esphome_ns.namespace("elm327_ble")
Elm327Ble = elm327_ble_ns.class_(
    "Elm327Ble", cg.PollingComponent, ble_client.BLEClientNode
)


def hex_service(value: str) -> str:
    """A UDS request without PCI, e.g. "2101" or "22 0E 01"."""
    value = cv.string_strict(value).replace(" ", "").upper()
    if not re.fullmatch(r"([0-9A-F]{2}){1,7}", value):
        raise cv.Invalid("service must be 1-7 bytes of hex, e.g. '2101'")
    return value


QUERY_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.string_strict,
        cv.Required(CONF_REQUEST_ID): cv.int_range(min=0, max=0x7FF),
        cv.Required(CONF_RESPONSE_ID): cv.int_range(min=0, max=0x7FF),
        cv.Required(CONF_SERVICE): hex_service,
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Elm327Ble),
            # Queries polled on top of what other components register; their replies are logged and shown by
            # the raw_response text sensor.
            cv.Optional(CONF_QUERIES, default=[]): cv.ensure_list(QUERY_SCHEMA),
            # 16-bit GATT UUIDs; the defaults are the usual ones (one characteristic both ways).
            cv.Optional(CONF_SERVICE_UUID, default=0xFFE0): cv.hex_uint16_t,
            cv.Optional(CONF_CHARACTERISTIC_UUID, default=0xFFE1): cv.hex_uint16_t,
            # How long to wait for the adapter's '>' prompt after each command.
            cv.Optional(
                CONF_COMMAND_TIMEOUT, default="5s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(ble_client.BLE_CLIENT_SCHEMA)
)

HUB_CHILD_SCHEMA = cv.Schema({cv.GenerateID(CONF_ELM327_BLE_ID): cv.use_id(Elm327Ble)})

_request_result_slot = cg.slot_counter("ELM327_BLE_RESULT_CALLBACK_COUNT")
_request_cycle_end_slot = cg.slot_counter("ELM327_BLE_CYCLE_END_CALLBACK_COUNT")
_request_disconnect_slot = cg.slot_counter("ELM327_BLE_DISCONNECT_CALLBACK_COUNT")


def request_result_listener(hub: MockObj) -> None:
    """Reserve one add_result_callback() slot on hub, for a component that registers in setup()."""
    _request_result_slot(str(hub))


def request_cycle_end_listener(hub: MockObj) -> None:
    """Reserve one add_cycle_end_callback() slot on hub."""
    _request_cycle_end_slot(str(hub))


def request_disconnect_listener(hub: MockObj) -> None:
    """Reserve one add_disconnect_callback() slot on hub."""
    _request_disconnect_slot(str(hub))


automation.register_apply_action(
    "elm327_ble.poll",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(Elm327Ble)}),
    automation.ApplyCall("request_poll()"),
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await ble_client.register_ble_node(var, config)
    cg.add(var.set_service_uuid16(config[CONF_SERVICE_UUID]))
    cg.add(var.set_char_uuid16(config[CONF_CHARACTERISTIC_UUID]))
    cg.add(var.set_command_timeout(config[CONF_COMMAND_TIMEOUT]))
    for q in config[CONF_QUERIES]:
        cg.add(
            var.add_query(
                q[CONF_NAME],
                q[CONF_REQUEST_ID],
                q[CONF_RESPONSE_ID],
                q[CONF_SERVICE],
                False,
            )
        )
