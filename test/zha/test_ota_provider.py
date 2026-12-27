"""Tests for custom_components/daibee/ota.py against the installed zigpy.

The DaiBee provider is added to a real zigpy OTA manager, and the manager must then
offer a DaiBee OTA file from the folder to a DaiBee device (and only to it), the
same way ZHA asks it when a device queries for an update.

Run: test/run_quirk_tests.sh (same environments as the quirk tests)
"""

from __future__ import annotations

import importlib.util
import sys
import types
from pathlib import Path
from unittest.mock import MagicMock

import pytest
import zigpy.config
import zigpy.ota
import zigpy.types as t
from zigpy.ota.image import ElementTagId, FieldControl, HeaderString, OTAImage, OTAImageHeader, SubElement
from zigpy.ota.providers import AdvancedFileProvider
from zigpy.zcl.clusters.general import Ota

COMPONENT = Path(__file__).resolve().parents[2] / "custom_components" / "daibee"
MANUF_CODE = 0x131B
IMAGE_TYPE = 0xDA1B


def load_ota_module():
    """Import custom_components/daibee/ota.py without Home Assistant (it only needs const.py)."""
    pkg = types.ModuleType("daibee_test_pkg")
    pkg.__path__ = [str(COMPONENT)]
    sys.modules["daibee_test_pkg"] = pkg
    for name in ("const", "ota"):
        spec = importlib.util.spec_from_file_location(f"daibee_test_pkg.{name}", COMPONENT / f"{name}.py")
        mod = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = mod
        spec.loader.exec_module(mod)
    return sys.modules["daibee_test_pkg.ota"]


ota_mod = load_ota_module()


def ota_file(version: int, manufacturer: int = MANUF_CODE, image_type: int = IMAGE_TYPE) -> bytes:
    sub = SubElement(tag_id=ElementTagId.UPGRADE_IMAGE, data=b"\x5a" * 64)
    header = OTAImageHeader(
        upgrade_file_id=OTAImageHeader.MAGIC_VALUE,
        header_version=0x0100,
        header_length=56,
        field_control=FieldControl(0),
        manufacturer_id=manufacturer,
        image_type=image_type,
        file_version=version,
        stack_version=2,
        header_string=HeaderString("DaiBee"),
        image_size=56 + len(sub.serialize()),
    )
    return OTAImage(header=header, subelements=[sub]).serialize()


def manager(enabled: bool = True):
    ota = zigpy.ota.OTA(zigpy.config.SCHEMA_OTA({zigpy.config.CONF_OTA_ENABLED: enabled}), MagicMock())
    ota._providers.clear()  # no default (internet) providers in the test
    return ota


def device(manufacturer_id: int = MANUF_CODE):
    dev = MagicMock()
    dev.manufacturer_id = manufacturer_id
    dev.ieee = t.EUI64.convert("00:11:22:33:44:55:66:77")
    return dev


def query(current: int, manufacturer: int = MANUF_CODE):
    return Ota.ServerCommandDefs.query_next_image.schema(
        field_control=Ota.QueryNextImageCommand.FieldControl(0)
        if hasattr(Ota, "QueryNextImageCommand")
        else 0,
        manufacturer_code=manufacturer,
        image_type=IMAGE_TYPE,
        current_file_version=current,
    )


def versions(result) -> list[int]:
    upgrades = getattr(result, "upgrades", result)
    return sorted(img.version for img in upgrades)


@pytest.fixture
def folder(tmp_path):
    (tmp_path / "daibee-0.4.0.zigbee").write_bytes(ota_file(0x00000400))
    (tmp_path / "README.md").write_text("not an image")
    return tmp_path


def test_add_provider_once(folder):
    ota = manager()
    p = ota_mod.add_provider(ota, folder)
    assert type(p) is AdvancedFileProvider
    assert Path(p.path) == folder
    assert tuple(p.manufacturer_ids) == (MANUF_CODE,)
    assert ota._providers == [p]
    assert ota_mod.add_provider(ota, folder) is p  # again: no duplicate
    assert ota._providers == [p]
    assert ota_mod.is_daibee_provider(p, folder)
    assert not ota_mod.is_daibee_provider(p, folder / "other")


def test_user_yaml_provider_is_not_taken_over(folder):
    ota = manager()
    yaml_provider = AdvancedFileProvider(path=folder)  # all manufacturers, from YAML
    ota._providers.append(yaml_provider)
    p = ota_mod.add_provider(ota, folder)
    assert p is not yaml_provider
    assert ota._providers == [yaml_provider, p]
    ota_mod.remove_provider(ota, p)
    assert ota._providers == [yaml_provider]
    ota_mod.remove_provider(ota, p)  # gone already: no error


@pytest.mark.asyncio
async def test_manager_offers_the_daibee_image(folder):
    ota = manager()
    ota_mod.add_provider(ota, folder)
    assert versions(await ota.get_ota_images(device(), query(0x00000301))) == [0x00000400]
    assert versions(await ota.get_ota_images(device(), query(0x00000400))) == []  # up to date


@pytest.mark.asyncio
async def test_other_devices_get_nothing(folder):
    ota = manager()
    ota_mod.add_provider(ota, folder)
    assert versions(await ota.get_ota_images(device(0x1234), query(0, manufacturer=0x1234))) == []


def test_ota_switched_off_in_zha():
    with pytest.raises(ota_mod.OtaUnavailable, match="switched off"):
        ota_mod.add_provider(manager(enabled=False), Path("/x"))


def test_unexpected_manager():
    with pytest.raises(ota_mod.OtaUnavailable, match="does not allow"):
        ota_mod.add_provider(object(), Path("/x"))


def test_zha_ota_manager_errors():
    with pytest.raises(ota_mod.OtaUnavailable):
        ota_mod.zha_ota_manager(MagicMock())  # no Home Assistant ZHA here, or no gateway
