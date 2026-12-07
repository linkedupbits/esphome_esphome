from esphome import automation, pins
import esphome.codegen as cg
from esphome.components.const import CONF_DEVICE_TYPE
from esphome.components.esp32_hosted import CONF_HANDSHAKE_PIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_DEVICE_ID,
    CONF_ID,
    CONF_MISO_PIN,
    CONF_MODEL,
    CONF_MOSI_PIN,
)
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DOMAIN = "fireangel"

fireangel_ns = cg.esphome_ns.namespace("fireangel")
FireAngelComponent = fireangel_ns.class_("FireAngelComponent", cg.Component)

CONF_FIREANGEL_ID = "fireangel_id"

# Defined only when an alarm is configured, so the hub's alarm list compiles out otherwise.
request_alarm_slot = cg.slot_counter("FIREANGEL_ALARM_COUNT")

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
        # Pin names follow the radio module's own labels: it is the SPI controller, so data
        # from the module arrives on MOSI and the gateway answers on MISO.
        cv.Required(CONF_CS_PIN): pins.internal_gpio_input_pin_schema,
        cv.Required(CONF_CLK_PIN): pins.internal_gpio_input_pin_schema,
        cv.Required(CONF_MOSI_PIN): pins.internal_gpio_input_pin_schema,
        cv.Required(CONF_MISO_PIN): pins.internal_gpio_output_pin_schema,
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
        await cg.gpio_pin_expression(config[CONF_CS_PIN]),
        await cg.gpio_pin_expression(config[CONF_CLK_PIN]),
        await cg.gpio_pin_expression(config[CONF_MOSI_PIN]),
        await cg.gpio_pin_expression(config[CONF_MISO_PIN]),
        await cg.gpio_pin_expression(config[CONF_HANDSHAKE_PIN]),
        config[CONF_DEVICE_ID],
        config[CONF_MODEL],
        config[CONF_DEVICE_TYPE],
    )
    await cg.register_component(var, config)


automation.register_apply_action(
    "fireangel.test_all",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(FireAngelComponent)}),
    automation.ApplyCall("test_all()"),
)
