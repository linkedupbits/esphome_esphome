"""Build the Leaf C++ tests with the callback slots that its to_code would reserve."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        cg.add_define("ELM327_RESULT_CALLBACK_COUNT", 1)
        cg.add_define("ELM327_CYCLE_END_CALLBACK_COUNT", 1)
        cg.add_define("ELM327_DISCONNECT_CALLBACK_COUNT", 1)

    manifest.to_code = to_code
