from esphome import pins
import esphome.codegen as cg
from esphome.components.esp32_hosted import CONF_HANDSHAKE_PIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_ID,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
)
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DOMAIN = "fireangel"

fireangel_ns = cg.esphome_ns.namespace("fireangel")
FireAngelComponent = fireangel_ns.class_("FireAngelComponent", cg.Component)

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
    )
    await cg.register_component(var, config)
