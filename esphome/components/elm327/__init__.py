import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_NAME, CONF_SERVICE
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DOMAIN = "elm327"
DEPENDENCIES = ["uart"]
MULTI_CONF = True

CONF_ELM327_ID = "elm327_id"
CONF_QUERIES = "queries"
CONF_REQUEST_ID = "request_id"
CONF_RESPONSE_ID = "response_id"
CONF_COMMAND_TIMEOUT = "command_timeout"

# Matches Query::MAX_NAME_LEN in elm_client.h, which sizes the raw_response buffer.
MAX_QUERY_NAME_LEN = 32

elm327_ns = cg.esphome_ns.namespace("elm327")
Elm327 = elm327_ns.class_("Elm327", cg.Component, uart.UARTDevice)


def hex_service(value: str) -> str:
    """A UDS request without PCI, e.g. "2101" or "22 0E 01"."""
    value = cv.string_strict(value).replace(" ", "").upper()
    if not re.fullmatch(r"([0-9A-F]{2}){1,7}", value):
        raise cv.Invalid("service must be 1-7 bytes of hex, e.g. '2101'")
    return value


QUERY_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_NAME): cv.All(
            cv.string_strict, cv.Length(max=MAX_QUERY_NAME_LEN)
        ),
        cv.Required(CONF_REQUEST_ID): cv.int_range(min=0, max=0x7FF),
        cv.Required(CONF_RESPONSE_ID): cv.int_range(min=0, max=0x7FF),
        cv.Required(CONF_SERVICE): hex_service,
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Elm327),
            # Queries sent on each poll on top of what other components register; their replies are logged and
            # shown by the raw_response text sensor.
            cv.Optional(CONF_QUERIES, default=[]): cv.ensure_list(QUERY_SCHEMA),
            # How long to wait for the adapter's '>' prompt after each command.
            cv.Optional(
                CONF_COMMAND_TIMEOUT, default="5s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    DOMAIN, require_tx=True, require_rx=True
)

_request_result_slot = cg.slot_counter("ELM327_RESULT_CALLBACK_COUNT")
_request_cycle_end_slot = cg.slot_counter("ELM327_CYCLE_END_CALLBACK_COUNT")
_request_disconnect_slot = cg.slot_counter("ELM327_DISCONNECT_CALLBACK_COUNT")
_request_query_slot = cg.slot_counter("ELM327_QUERY_COUNT")


def request_result_listener(hub: MockObj) -> None:
    """Reserve one add_result_callback() slot on hub, for a component that registers in setup()."""
    _request_result_slot(str(hub))


def request_cycle_end_listener(hub: MockObj) -> None:
    """Reserve one add_cycle_end_callback() slot on hub."""
    _request_cycle_end_slot(str(hub))


def request_disconnect_listener(hub: MockObj) -> None:
    """Reserve one add_disconnect_callback() slot on hub."""
    _request_disconnect_slot(str(hub))


def request_query_slots(hub: MockObj, count: int) -> None:
    """Reserve room in hub's query table for count add_query() calls."""
    for _ in range(count):
        _request_query_slot(str(hub))


automation.register_apply_action(
    "elm327.poll",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(Elm327)}),
    automation.ApplyCall("request_poll()"),
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config, cg.RawExpression("ELM327_QUERY_COUNT"))
    # The define must exist; one spare slot when there are no queries
    request_query_slots(var, len(config[CONF_QUERIES]) or 1)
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
