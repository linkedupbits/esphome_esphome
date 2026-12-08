from esphome.components import button
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_FIREANGEL_ID, DOMAIN, FireAngelComponent

DEPENDENCIES = [DOMAIN]

CONF_SILENCE = "silence"
CONF_START_CO_ALARM = "start_co_alarm"
CONF_START_HEAT_ALARM = "start_heat_alarm"
CONF_START_SMOKE_ALARM = "start_smoke_alarm"
CONF_TEST_ALL = "test_all"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_FIREANGEL_ID): cv.use_id(FireAngelComponent),
        cv.Optional(CONF_SILENCE): button.button_schema(
            button.ApplyButton, icon="mdi:volume-off"
        ),
        # Sounds every alarm on the network.
        cv.Optional(CONF_TEST_ALL): button.button_schema(
            button.ApplyButton, icon="mdi:bullhorn"
        ),
        # A real alarm on every alarm on the network, reported as a fire or as CO; it sounds
        # until silenced. Pressed during the alarms' hush period, it sounds when that ends.
        cv.Optional(CONF_START_SMOKE_ALARM): button.button_schema(
            button.ApplyButton, icon="mdi:smoke-detector-variant-alert"
        ),
        cv.Optional(CONF_START_HEAT_ALARM): button.button_schema(
            button.ApplyButton, icon="mdi:fire-alert"
        ),
        cv.Optional(CONF_START_CO_ALARM): button.button_schema(
            button.ApplyButton, icon="mdi:molecule-co"
        ),
    }
)


async def to_code(config: ConfigType) -> None:
    buttons = button.sub_buttons(config, parent=config[CONF_FIREANGEL_ID])
    await buttons(CONF_SILENCE, None, apply="silence()")
    await buttons(CONF_TEST_ALL, None, apply="test_all()")
    for key, device_type in (
        (CONF_START_SMOKE_ALARM, "WISAFE2_DEVICE_TYPE_SMOKE"),
        (CONF_START_HEAT_ALARM, "WISAFE2_DEVICE_TYPE_HEAT"),
        (CONF_START_CO_ALARM, "WISAFE2_DEVICE_TYPE_CO"),
    ):
        await buttons(key, None, apply=f"start_alarm(fireangel::{device_type})")
