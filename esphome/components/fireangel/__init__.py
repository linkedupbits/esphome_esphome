import esphome.codegen as cg
from esphome.components import spi_peripheral
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["spi_peripheral"]
DOMAIN = "fireangel"

# Component-local: esphome/const.py is frozen, and no other component needs this yet.
CONF_SPI_PERIPHERAL_ID = "spi_peripheral_id"

fireangel_ns = cg.esphome_ns.namespace("fireangel")
FireAngelComponent = fireangel_ns.class_(
    "FireAngelComponent", cg.Component, spi_peripheral.SPIPeripheralDevice
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(FireAngelComponent),
        cv.GenerateID(CONF_SPI_PERIPHERAL_ID): cv.use_id(
            spi_peripheral.SPIPeripheralComponent
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    bus = await cg.get_variable(config[CONF_SPI_PERIPHERAL_ID])
    var = cg.new_Pvariable(config[CONF_ID], bus)
    await cg.register_component(var, config)
    cg.add(bus.set_device(var))
