from esphome.components import button
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_REFRESH
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_FIREANGEL_ID, DOMAIN, FireAngelComponent, get_alarm

DEPENDENCIES = [DOMAIN]

CONF_SILENCE = "silence"
CONF_START_CO_ALARM = "start_co_alarm"
CONF_START_HEAT_ALARM = "start_heat_alarm"
CONF_START_SMOKE_ALARM = "start_smoke_alarm"
CONF_TEST_ALL = "test_all"

_HUB_BUTTONS = (
    CONF_SILENCE,
    CONF_TEST_ALL,
    CONF_START_SMOKE_ALARM,
    CONF_START_HEAT_ALARM,
    CONF_START_CO_ALARM,
)


def _validate_entry(config: ConfigType) -> ConfigType:
    """An entry with an address holds that alarm's buttons; one without holds the hub's."""
    if CONF_ADDRESS in config:
        if hub_buttons := [key for key in _HUB_BUTTONS if key in config]:
            raise cv.Invalid(
                f"These buttons act on the whole network, so they go in an entry "
                f"without an address: {', '.join(hub_buttons)}"
            )
    elif CONF_REFRESH in config:
        raise cv.Invalid("refresh needs the address of the alarm it asks")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_FIREANGEL_ID): cv.use_id(FireAngelComponent),
            # The alarm's 24-bit WiSafe2 device id, for its own buttons.
            cv.Optional(CONF_ADDRESS): cv.hex_int_range(min=0, max=0xFFFFFF),
            # Asks the alarm for its status; the answer comes seconds to minutes later.
            cv.Optional(CONF_REFRESH): button.button_schema(
                button.ApplyButton, icon="mdi:refresh"
            ),
            cv.Optional(CONF_SILENCE): button.button_schema(
                button.ApplyButton, icon="mdi:volume-off"
            ),
            # Sounds every alarm on the network.
            cv.Optional(CONF_TEST_ALL): button.button_schema(
                button.ApplyButton, icon="mdi:bullhorn"
            ),
            # A real alarm on every alarm on the network, reported as a fire or as CO; it
            # sounds until silenced. Pressed during the alarms' hush period, it sounds when
            # that ends.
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
    ),
    _validate_entry,
)


def _final_validate(config: ConfigType) -> ConfigType:
    if (address := config.get(CONF_ADDRESS)) is None:
        return config
    entries = fv.platform_entries(
        domain="button",
        platform=DOMAIN,
        match={CONF_FIREANGEL_ID: config[CONF_FIREANGEL_ID], CONF_ADDRESS: address},
    )
    if len(entries) > 1:
        raise cv.Invalid(
            f"Alarm 0x{address:06X} is listed more than once under button; "
            "put all of its button entities in one entry",
            path=[CONF_ADDRESS],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    buttons = button.sub_buttons(config, parent=config[CONF_FIREANGEL_ID])
    if CONF_ADDRESS in config:
        alarm = await get_alarm(config)
        await buttons(CONF_REFRESH, None, apply=f"refresh({alarm})")
        return
    await buttons(CONF_SILENCE, None, apply="silence()")
    await buttons(CONF_TEST_ALL, None, apply="test_all()")
    for key, device_type in (
        (CONF_START_SMOKE_ALARM, "WISAFE2_DEVICE_TYPE_SMOKE"),
        (CONF_START_HEAT_ALARM, "WISAFE2_DEVICE_TYPE_HEAT"),
        (CONF_START_CO_ALARM, "WISAFE2_DEVICE_TYPE_CO"),
    ):
        await buttons(key, None, apply=f"start_alarm(fireangel::{device_type})")
