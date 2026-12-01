from esphome import pins
import esphome.codegen as cg
from esphome.components.const import CONF_HOST
from esphome.components.esp32 import variant_filtered_enum
from esphome.components.esp32.const import (
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H4,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.spi import CONF_SPI_MODE
import esphome.config_validation as cv
from esphome.const import (
    CONF_CLK_PIN,
    CONF_CS_PIN,
    CONF_ID,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["esp32"]
DOMAIN = "spi_peripheral"
MULTI_CONF = True

# Component-local: esphome/const.py is frozen, and no other component needs these yet.
CONF_TRANSACTION_SIZE = "transaction_size"
CONF_QUEUE_DEPTH = "queue_depth"

# SPI1_HOST is reserved for flash/PSRAM on every variant and is never offered here.
# SPI3_HOST only exists on variants with a second general-purpose GPSPI controller
# (SOC_SPI_PERIPH_NUM > 2 in the real ESP-IDF soc_caps.h for each chip, checked directly
# against the vendor headers rather than assumed from the variant family name - ESP32H4
# has it despite its H-series siblings not).
_TWO_HOST_VARIANTS = (
    VARIANT_ESP32,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S31,
)
_ONE_HOST_VARIANTS = (
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32H2,
    VARIANT_ESP32H21,
)
SPI_HOSTS_BY_VARIANT = {
    **{variant: ["SPI2_HOST", "SPI3_HOST"] for variant in _TWO_HOST_VARIANTS},
    **{variant: ["SPI2_HOST"] for variant in _ONE_HOST_VARIANTS},
}

# Named (not inlined into CONFIG_SCHEMA) so it's independently unit-testable, mirroring
# microphone._validate_esp32_variant in the i2s_audio component.
_validate_host = cv.All(
    cv.only_on_esp32, variant_filtered_enum(SPI_HOSTS_BY_VARIANT, upper=True)
)

spi_peripheral_ns = cg.esphome_ns.namespace("spi_peripheral")
SPIPeripheralComponent = spi_peripheral_ns.class_(
    "SPIPeripheralComponent", cg.Component
)
SPIPeripheralDevice = spi_peripheral_ns.class_("SPIPeripheralDevice")

# Not reused from esphome.components.spi: that enum lives in the (master-mode-only) spi
# component, and pulling it in would require spi_peripheral to depend on an unrelated
# component just for four constants. CPOL/CPHA mode numbering is a standard SPI concept,
# not something owned by that component.
SPIMode = spi_peripheral_ns.enum("SPIMode")
SPI_MODE_OPTIONS = {
    "MODE0": SPIMode.MODE0,
    "MODE1": SPIMode.MODE1,
    "MODE2": SPIMode.MODE2,
    "MODE3": SPIMode.MODE3,
    0: SPIMode.MODE0,
    1: SPIMode.MODE1,
    2: SPIMode.MODE2,
    3: SPIMode.MODE3,
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SPIPeripheralComponent),
            # The controller (the WiSafe2 radio module, in the motivating use case) drives
            # most of these into us, so from our side they're logically inputs - except MOSI,
            # confirmed on real hardware: ESP-IDF's spicommon_bus_initialize_io() always wires
            # MOSI's GPIO-matrix *output* signal too, unconditionally, regardless of which
            # side is the bus controller, so it needs a real output-capable pin or
            # gpio_matrix_output() silently logs "GPIO number error" and does nothing. CLK and
            # CS are genuinely input-only here and don't have this problem.
            cv.Required(CONF_MOSI_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_MISO_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_CLK_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_CS_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_SPI_MODE, default="MODE0"): cv.enum(
                SPI_MODE_OPTIONS, upper=True
            ),
            # Absorbs the "does the controller toggle CS once per byte, or hold it low for a
            # whole frame" hardware unknown without an API change later: 1-byte transactions
            # requeued continuously, or one transaction_size-d buffer per frame.
            cv.Optional(CONF_TRANSACTION_SIZE, default=1): cv.int_range(min=1, max=64),
            cv.Optional(CONF_QUEUE_DEPTH, default=4): cv.int_range(min=2, max=16),
            # SPI2_HOST always exists and is valid on every variant, so it's a safe
            # universal default; only variants with a second GPSPI controller can pick
            # SPI3_HOST instead.
            cv.Optional(CONF_HOST, default="SPI2_HOST"): _validate_host,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    # Arduino-ESP32's SPIClass has no peripheral-mode API; only ESP-IDF exposes the
    # vendor driver header that implements this (driver/spi_slave.h).  # NOLINT
    cv.only_with_framework("esp-idf"),
)


def _final_validate(_: ConfigType) -> None:
    # Two instances on the same host would both call spi_slave_initialize() on the same  # NOLINT
    # ESP-IDF SPI controller; the second one fails at runtime (ESP_ERR_INVALID_STATE)
    # rather than at config time, so catch the conflict here instead.
    full_config = fv.full_config.get()
    seen_by_host: dict[str, ConfigType] = {}
    for config in full_config[DOMAIN]:
        host = config[CONF_HOST]
        if (other := seen_by_host.get(host)) is not None:
            raise cv.Invalid(
                f"SPI host '{host}' is already used by '{other[CONF_ID]}' - each "
                "spi_peripheral instance needs its own host"
            )
        seen_by_host[host] = config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    mosi = await cg.gpio_pin_expression(config[CONF_MOSI_PIN])
    miso = await cg.gpio_pin_expression(config[CONF_MISO_PIN])
    clk = await cg.gpio_pin_expression(config[CONF_CLK_PIN])
    cs = await cg.gpio_pin_expression(config[CONF_CS_PIN])
    var = cg.new_Pvariable(
        config[CONF_ID],
        mosi,
        miso,
        clk,
        cs,
        config[CONF_SPI_MODE],
        config[CONF_TRANSACTION_SIZE],
        config[CONF_QUEUE_DEPTH],
        cg.RawExpression(config[CONF_HOST]),
    )
    await cg.register_component(var, config)
