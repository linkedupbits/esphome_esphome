from collections.abc import Callable
from dataclasses import dataclass, field

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components.const import CONF_DEVICE_TYPE
from esphome.components.esp32_hosted import CONF_HANDSHAKE_PIN
from esphome.components.spi_peripheral import SPIPeripheralComponent
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_DEVICE_ID, CONF_ID, CONF_MODEL, CONF_TYPE
from esphome.core import ID, core_data_accessor
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["spi_peripheral"]
DOMAIN = "fireangel"

CONF_SPI_PERIPHERAL_ID = "spi_peripheral_id"

fireangel_ns = cg.esphome_ns.namespace("fireangel")
FireAngelComponent = fireangel_ns.class_("FireAngelComponent", cg.Component)

FireAngelAlarm = fireangel_ns.class_("FireAngelAlarm")

CONF_FIREANGEL_ID = "fireangel_id"

register_alarm = cg.slot_list("FIREANGEL_ALARM_COUNT", "register_alarm", DOMAIN)

# Platform entries that list an alarm: its hub and the alarm's 24-bit WiSafe2 device id, as the
# hub logs it when it finds the alarm.
ALARM_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_FIREANGEL_ID): cv.use_id(FireAngelComponent),
        cv.Required(CONF_ADDRESS): cv.hex_int_range(min=0, max=0xFFFFFF),
    }
)


@dataclass
class FireAngelData:
    # (hub id, address) -> the alarm object shared by every platform entry for that alarm
    alarms: dict[tuple[str, int], MockObj] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, FireAngelData)


def final_validate_alarm_entry(domain: str) -> Callable[[ConfigType], ConfigType]:
    """Reject a second entry of this domain for the same alarm."""
    return fv.unique_platform_key(
        domain=domain,
        platform=DOMAIN,
        keys=(CONF_FIREANGEL_ID, CONF_ADDRESS),
        message=f"Alarm 0x{{address:06X}} is listed more than once under {domain}; "
        f"put all of its {domain} entities in one entry",
    )


async def get_alarm(config: ConfigType) -> MockObj:
    """Return the alarm an entry lists, created and registered with its hub on first use."""
    hub = await cg.get_variable(config[CONF_FIREANGEL_ID])
    address = config[CONF_ADDRESS]
    key = (str(config[CONF_FIREANGEL_ID]), address)
    alarms = _get_data().alarms
    if (var := alarms.get(key)) is None:
        alarm_id = ID(
            f"{config[CONF_FIREANGEL_ID].id}_alarm_{address:06x}",
            is_declaration=True,
            type=FireAngelAlarm,
        )
        var = alarms[key] = cg.new_Pvariable(alarm_id, address)
        cg.add(register_alarm(hub, var))
    return var


# Mirrors the WISAFE2_DEVICE_TYPE_* constants in wisafe2_protocol.h - keep in sync with that file.
DEVICE_TYPE_OPTIONS = {
    "SMOKE": 0x81,
    "HEAT": 0x82,
    "CO": 0x41,
}

# The gateway joins the mesh as a virtual node with this identity; defaults mirror the original
# ws2mqtt project's hardcoded placeholder (a 24-bit id that's vanishingly unlikely to collide with
# a real device, and an ST-630-DE model/smoke device type so the controller treats it as a normal
# detector).
DEFAULT_DEVICE_ID = 0x317E33
DEFAULT_MODEL = 0x047C

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FireAngelComponent),
        # The bus the radio module drives as SPI controller, mode 0 with one byte per transaction.
        cv.GenerateID(CONF_SPI_PERIPHERAL_ID): cv.use_id(SPIPeripheralComponent),
        cv.Required(CONF_HANDSHAKE_PIN): pins.internal_gpio_output_pin_schema,
        cv.Optional(CONF_DEVICE_ID, default=DEFAULT_DEVICE_ID): cv.hex_int_range(
            min=0, max=0xFFFFFF
        ),
        cv.Optional(CONF_MODEL, default=DEFAULT_MODEL): cv.hex_uint16_t,
        cv.Optional(CONF_DEVICE_TYPE, default="SMOKE"): cv.enum(
            DEVICE_TYPE_OPTIONS, upper=True
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(
        config[CONF_ID],
        await cg.get_variable(config[CONF_SPI_PERIPHERAL_ID]),
        await cg.gpio_pin_expression(config[CONF_HANDSHAKE_PIN]),
        config[CONF_DEVICE_ID],
        config[CONF_MODEL],
        config[CONF_DEVICE_TYPE],
    )
    await cg.register_component(var, config)


_HUB_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(FireAngelComponent)}
)

# The device type a started alarm is reported from (WISAFE2_DEVICE_TYPE_* in wisafe2_protocol.h);
# it does not limit which alarms sound.
ALARM_TYPES = {"smoke": 0x81, "heat": 0x82, "co": 0x41}

automation.register_apply_action(
    "fireangel.test_all", _HUB_ACTION_SCHEMA, automation.ApplyCall("test_all()")
)
automation.register_apply_action(
    "fireangel.silence", _HUB_ACTION_SCHEMA, automation.ApplyCall("silence()")
)
# Makes every alarm sound as if a device of that type had detected a fire or CO, until silenced.
# During the alarms' hush period it is held and sounds when that ends.
automation.register_apply_action(
    "fireangel.start_alarm",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(FireAngelComponent),
            cv.Required(CONF_TYPE): cv.enum(ALARM_TYPES, lower=True),
        }
    ),
    automation.ApplyCall("start_alarm({})", ((CONF_TYPE, cg.uint8),)),
)
