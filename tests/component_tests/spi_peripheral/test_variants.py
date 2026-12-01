"""Tests for spi_peripheral's per-variant SPI host selection."""

import pytest

from esphome import config_validation as cv
from esphome.components import spi_peripheral
from esphome.components.esp32 import KEY_VARIANT
from esphome.components.esp32.const import VARIANT_ESP32C3, VARIANT_ESP32S3
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


def _set_variant(set_core_config: SetCoreConfigCallable, variant: str) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: variant})


def test_second_host_available_on_dual_gpspi_variant(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_variant(set_core_config, VARIANT_ESP32S3)
    assert spi_peripheral._validate_host("SPI2_HOST") == "SPI2_HOST"
    assert spi_peripheral._validate_host("SPI3_HOST") == "SPI3_HOST"


def test_second_host_rejected_on_single_gpspi_variant(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_variant(set_core_config, VARIANT_ESP32C3)
    assert spi_peripheral._validate_host("SPI2_HOST") == "SPI2_HOST"
    with pytest.raises(cv.Invalid, match="Unknown value"):
        spi_peripheral._validate_host("SPI3_HOST")
