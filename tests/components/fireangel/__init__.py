from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # fireangel.cpp/.h pull in spi_peripheral.h, which needs real ESP-IDF driver headers with no
    # host-platform backend. Exclude the hub wiring from the host unit test build and keep only
    # the pure protocol/framing logic this directory's gtest actually exercises.
    manifest.resources = [
        r
        for r in manifest.resources
        if r.resource not in ("fireangel.cpp", "fireangel.h")
    ]
    manifest.dependencies = [d for d in manifest.dependencies if d != "spi_peripheral"]
