import esphome.codegen as cg
from esphome.components import ble_client, elm327
import esphome.config_validation as cv
from esphome.const import CONF_CHARACTERISTIC_UUID, CONF_SERVICE_UUID
from esphome.types import ConfigType

AUTO_LOAD = ["elm327"]
CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["esp32", "ble_client"]
DOMAIN = "elm327_ble"

elm327_ble_ns = cg.esphome_ns.namespace("elm327_ble")
Elm327Ble = elm327_ble_ns.class_("Elm327Ble", elm327.Elm327, ble_client.BLEClientNode)

CONFIG_SCHEMA = elm327.ELM327_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(Elm327Ble),
        # 16-bit GATT UUIDs; the defaults are the usual ones (one characteristic both ways).
        cv.Optional(CONF_SERVICE_UUID, default=0xFFE0): cv.hex_uint16_t,
        cv.Optional(CONF_CHARACTERISTIC_UUID, default=0xFFE1): cv.hex_uint16_t,
    }
).extend(ble_client.BLE_CLIENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = await elm327.new_elm327(config)
    await ble_client.register_ble_node(var, config)
    cg.add(var.set_service_uuid16(config[CONF_SERVICE_UUID]))
    cg.add(var.set_char_uuid16(config[CONF_CHARACTERISTIC_UUID]))
