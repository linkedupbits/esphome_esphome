"""Build the Elm327 C++ tests with its callback slots and the raw_response text sensor."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        # The tests register these in C++, which no configured component asks for
        cg.add_define("ELM327_RESULT_CALLBACK_COUNT", 2)
        cg.add_define("ELM327_CYCLE_END_CALLBACK_COUNT", 1)
        cg.add_define("ELM327_DISCONNECT_CALLBACK_COUNT", 1)
        cg.add_define("USE_TEXT_SENSOR")

    manifest.dependencies = manifest.dependencies + ["text_sensor"]
    manifest.to_code = to_code
