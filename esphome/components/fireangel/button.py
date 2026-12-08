from esphome.components import button
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_FIREANGEL_ID, DOMAIN, FireAngelComponent

DEPENDENCIES = [DOMAIN]

CONF_SILENCE = "silence"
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
    }
)


async def to_code(config: ConfigType) -> None:
    buttons = button.sub_buttons(config, parent=config[CONF_FIREANGEL_ID])
    await buttons(CONF_SILENCE, None, apply="silence()")
    await buttons(CONF_TEST_ALL, None, apply="test_all()")
