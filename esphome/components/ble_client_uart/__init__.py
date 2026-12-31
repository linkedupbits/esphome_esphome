import esphome.codegen as cg
from esphome.components import ble_client, ble_device_base, uart
import esphome.config_validation as cv
from esphome.const import CONF_CHARACTERISTIC_UUID, CONF_DEBUG, CONF_SERVICE_UUID
from esphome.types import ConfigType

CODEOWNERS = ["@linkedupbits"]
DOMAIN = "ble_client_uart"
DEPENDENCIES = ["ble_client"]
AUTO_LOAD = ["uart"]
MULTI_CONF = True

CONF_WRITE_CHARACTERISTIC_UUID = "write_characteristic_uuid"

ble_client_uart_ns = cg.esphome_ns.namespace("ble_client_uart")
BLEClientUART = ble_client_uart_ns.class_(
    "BLEClientUART",
    uart.VirtualUARTComponent,
    cg.Component,
    ble_client.BLEClientNode,
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.All(cv.declare_id(BLEClientUART), uart.mark_unclocked),
            # The defaults are those of the HM-10 module and its many copies
            cv.Optional(CONF_SERVICE_UUID, default="FFE0"): ble_device_base.bt_uuid,
            # Notifies with the bytes received
            cv.Optional(
                CONF_CHARACTERISTIC_UUID, default="FFE1"
            ): ble_device_base.bt_uuid,
            # Takes the bytes to send, on devices that do not use one characteristic for both
            cv.Optional(CONF_WRITE_CHARACTERISTIC_UUID): ble_device_base.bt_uuid,
            cv.Optional(CONF_DEBUG): uart.maybe_empty_debug,
        }
    )
    .extend(ble_client.BLE_CLIENT_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    notify_uuid = config[CONF_CHARACTERISTIC_UUID]
    var = await ble_client.new_ble_node_component(
        config,
        ble_device_base.uuid_constant(config[CONF_SERVICE_UUID]),
        ble_device_base.uuid_constant(notify_uuid),
        ble_device_base.uuid_constant(
            config.get(CONF_WRITE_CHARACTERISTIC_UUID, notify_uuid)
        ),
    )
    if debug := config.get(CONF_DEBUG):
        cg.add_global(uart.uart_ns.using)
        await uart.debug_to_code(debug, var)
