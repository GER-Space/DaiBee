"""Tests for the DaiBee Home Assistant integration (custom_components/daibee)."""

from __future__ import annotations

from pathlib import Path
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

import pytest
import zigpy.device
import zigpy.types as t
from zigpy.profiles import zha as zha_profile

from homeassistant.config_entries import ConfigEntryState
from homeassistant.core import HomeAssistant
from homeassistant.data_entry_flow import FlowResultType
from homeassistant.helpers import device_registry as dr, issue_registry as ir
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components import daibee
from custom_components.daibee import ota as daibee_ota
from custom_components.daibee.const import (
    CONF_COPY_FIRMWARE,
    CONF_OTA_FOLDER,
    CONF_REGISTER_OTA,
    DOMAIN,
    ISSUE_FIRMWARE_READY,
    ISSUE_OTA_UNAVAILABLE,
    ISSUE_QUIRK_NOT_APPLIED,
    ISSUE_QUIRK_UNAVAILABLE,
)

IEEE = "00:11:22:33:44:55:66:77"


# --- helpers ---------------------------------------------------------------------------


def make_zigpy_device(manufacturer="DaiBee", model="S21"):
    dev = zigpy.device.Device(MagicMock(), t.EUI64.convert(IEEE), 0x1234)
    ep = dev.add_endpoint(1)
    ep.profile_id = zha_profile.PROFILE_ID
    ep.device_type = zha_profile.DeviceType.THERMOSTAT
    for cid in (0x0000, 0x0003, 0x0201, 0x0202, 0xFC00):
        ep.add_input_cluster(cid)
    ep.add_output_cluster(0x0019)
    dev.manufacturer = manufacturer
    dev.model = model
    return dev


def apply_quirks(dev):
    """Resolve quirks like ZHA does (new or older quirks layout)."""
    try:
        from zha.quirks import DEVICE_REGISTRY

        return DEVICE_REGISTRY.resolve(dev)
    except ImportError:
        from zigpy.quirks import get_device

        return get_device(dev)


def zha_device(zigpy_dev):
    """Minimal stand-in for ZHA's Device object."""
    return SimpleNamespace(
        manufacturer=zigpy_dev.manufacturer, model=zigpy_dev.model, ieee=zigpy_dev.ieee, device=zigpy_dev
    )


def write_ota(path: Path, payload: bytes = b"firmware") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)
    return path


@pytest.fixture
def bundled(tmp_path, monkeypatch):
    """The integration's firmware folder, empty by default."""
    folder = tmp_path / "bundled"
    folder.mkdir()
    monkeypatch.setattr(daibee, "FIRMWARE_DIR", folder)
    return folder


@pytest.fixture
def ota_folder(hass: HomeAssistant, tmp_path):
    folder = tmp_path / "zigbee_ota"
    return folder


async def setup_daibee(
    hass: HomeAssistant, ota_folder: Path, copy: bool = True, register: bool | None = False
) -> MockConfigEntry:
    """register=None: an entry from before the option existed (default applies)."""
    options = {CONF_COPY_FIRMWARE: copy, CONF_OTA_FOLDER: str(ota_folder)}
    if register is not None:
        options[CONF_REGISTER_OTA] = register
    entry = MockConfigEntry(domain=DOMAIN, title="DaiBee", options=options)
    entry.add_to_hass(hass)
    assert await hass.config_entries.async_setup(entry.entry_id)
    await hass.async_block_till_done()
    return entry


def add_zha_entry(hass: HomeAssistant, state=ConfigEntryState.LOADED) -> MockConfigEntry:
    zha = MockConfigEntry(domain="zha", title="ZHA")
    zha.add_to_hass(hass)
    zha.mock_state(hass, state)
    return zha


def issue(hass: HomeAssistant, issue_id: str):
    return ir.async_get(hass).async_get_issue(DOMAIN, issue_id)


# --- config flow -------------------------------------------------------------------------


async def test_config_flow_single_entry(hass: HomeAssistant, bundled):
    result = await hass.config_entries.flow.async_init(DOMAIN, context={"source": "user"})
    assert result["type"] is FlowResultType.FORM
    result = await hass.config_entries.flow.async_configure(result["flow_id"], {})
    assert result["type"] is FlowResultType.CREATE_ENTRY
    assert result["options"] == {CONF_REGISTER_OTA: True, CONF_COPY_FIRMWARE: False, CONF_OTA_FOLDER: "zigbee_ota"}
    await hass.async_block_till_done()

    result = await hass.config_entries.flow.async_init(DOMAIN, context={"source": "user"})
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "single_instance_allowed"


async def test_options_flow_changes_folder(hass: HomeAssistant, bundled, tmp_path):
    write_ota(bundled / "daibee-0.2.0.zigbee")
    entry = await setup_daibee(hass, tmp_path / "first")
    assert (tmp_path / "first" / "daibee-0.2.0.zigbee").is_file()

    result = await hass.config_entries.options.async_init(entry.entry_id)
    assert result["type"] is FlowResultType.FORM
    result = await hass.config_entries.options.async_configure(
        result["flow_id"], {CONF_REGISTER_OTA: False, CONF_COPY_FIRMWARE: True, CONF_OTA_FOLDER: "  "}
    )
    assert result["errors"] == {CONF_OTA_FOLDER: "folder_required"}
    result = await hass.config_entries.options.async_configure(
        result["flow_id"],
        {CONF_REGISTER_OTA: False, CONF_COPY_FIRMWARE: True, CONF_OTA_FOLDER: str(tmp_path / "second")},
    )
    assert result["type"] is FlowResultType.CREATE_ENTRY
    await hass.async_block_till_done()
    assert entry.state is ConfigEntryState.LOADED
    assert (tmp_path / "second" / "daibee-0.2.0.zigbee").is_file()


# --- quirk ---------------------------------------------------------------------------------


async def test_setup_registers_quirk(hass: HomeAssistant, bundled, ota_folder):
    await setup_daibee(hass, ota_folder)
    quirked = apply_quirks(make_zigpy_device())
    assert type(quirked.endpoints[1].in_clusters[0xFC00]).__name__ == "DaiBeeCluster"
    assert daibee.has_quirk(quirked)
    assert not daibee.has_quirk(make_zigpy_device())
    assert issue(hass, ISSUE_QUIRK_UNAVAILABLE) is None


async def test_quirk_unavailable_issue(hass: HomeAssistant, bundled, ota_folder):
    with patch.object(daibee, "register_quirk", return_value="No module named 'zigpy'"):
        entry = await setup_daibee(hass, ota_folder)
    assert entry.state is ConfigEntryState.LOADED
    found = issue(hass, ISSUE_QUIRK_UNAVAILABLE)
    assert found is not None
    assert found.translation_placeholders == {"error": "No module named 'zigpy'"}


async def test_no_issue_when_zha_loads_after_daibee(hass: HomeAssistant, bundled, ota_folder):
    zha = add_zha_entry(hass, ConfigEntryState.NOT_LOADED)
    # Resolve only when ZHA asks, i.e. after DaiBee registered the quirk.
    with patch.object(daibee, "zha_devices", side_effect=lambda _: [zha_device(apply_quirks(make_zigpy_device()))]):
        await setup_daibee(hass, ota_folder)
        zha.mock_state(hass, ConfigEntryState.LOADED)
        await hass.async_block_till_done()
    assert issue(hass, ISSUE_QUIRK_NOT_APPLIED) is None


async def test_quirk_not_applied_issue_until_zha_reload(hass: HomeAssistant, bundled, ota_folder):
    zha = add_zha_entry(hass)
    dr.async_get(hass).async_get_or_create(
        config_entry_id=zha.entry_id, identifiers={("zha", IEEE)}, name="DaiBee S21", manufacturer="DaiBee"
    )
    dr.async_get(hass).async_update_device(
        dr.async_get(hass).async_get_device(identifiers={("zha", IEEE)}).id, name_by_user="Aircon living room"
    )
    devices = [zha_device(make_zigpy_device()), zha_device(make_zigpy_device(manufacturer="IKEA", model="Bulb"))]

    with patch.object(daibee, "zha_devices", return_value=devices):
        await setup_daibee(hass, ota_folder)
    found = issue(hass, ISSUE_QUIRK_NOT_APPLIED)
    assert found is not None
    assert found.translation_placeholders == {"devices": "Aircon living room"}

    # The user reloads ZHA: devices are now resolved with the quirk.
    with patch.object(daibee, "zha_devices", side_effect=lambda _: [zha_device(apply_quirks(make_zigpy_device()))]):
        zha.mock_state(hass, ConfigEntryState.NOT_LOADED)
        zha.mock_state(hass, ConfigEntryState.LOADED)
        await hass.async_block_till_done()
    assert issue(hass, ISSUE_QUIRK_NOT_APPLIED) is None


async def test_device_name_falls_back_to_ieee(hass: HomeAssistant, bundled, ota_folder):
    add_zha_entry(hass)
    with patch.object(daibee, "zha_devices", return_value=[zha_device(make_zigpy_device())]):
        await setup_daibee(hass, ota_folder)
    assert issue(hass, ISSUE_QUIRK_NOT_APPLIED).translation_placeholders == {"devices": IEEE}


async def test_zha_devices_reads_gateway(hass: HomeAssistant):
    gateway = SimpleNamespace(devices={"a": "device-a"})
    with patch("homeassistant.components.zha.helpers.get_zha_gateway", return_value=gateway):
        assert daibee.zha_devices(hass) == ["device-a"]
    with patch("homeassistant.components.zha.helpers.get_zha_gateway", side_effect=ValueError("no gateway")):
        assert daibee.zha_devices(hass) is None
    with patch("homeassistant.components.zha.helpers.get_zha_gateway", side_effect=ValueError("no gateway")):
        assert daibee.daibee_devices_without_quirk(hass) == []


# --- firmware ------------------------------------------------------------------------------


async def test_firmware_copied_and_old_versions_removed(hass: HomeAssistant, bundled, ota_folder):
    write_ota(bundled / "daibee-0.2.0.zigbee", b"new")
    write_ota(ota_folder / "daibee-0.1.0.zigbee", b"old")
    write_ota(ota_folder / "other-device.zigbee", b"other")
    await setup_daibee(hass, ota_folder)

    assert (ota_folder / "daibee-0.2.0.zigbee").read_bytes() == b"new"
    assert not (ota_folder / "daibee-0.1.0.zigbee").exists()
    assert (ota_folder / "other-device.zigbee").read_bytes() == b"other"
    assert not list(ota_folder.glob(".*.tmp"))
    assert issue(hass, ISSUE_FIRMWARE_READY) is None  # ZHA not running


async def test_firmware_ready_issue_while_zha_running(hass: HomeAssistant, bundled, ota_folder):
    zha = add_zha_entry(hass)
    write_ota(bundled / "daibee-0.2.0.zigbee")
    with patch.object(daibee, "zha_devices", return_value=[]):
        await setup_daibee(hass, ota_folder)
        found = issue(hass, ISSUE_FIRMWARE_READY)
        assert found is not None
        assert found.translation_placeholders == {"files": "daibee-0.2.0.zigbee", "folder": str(ota_folder)}

        zha.mock_state(hass, ConfigEntryState.NOT_LOADED)  # user reloads ZHA
        assert issue(hass, ISSUE_FIRMWARE_READY) is not None
        zha.mock_state(hass, ConfigEntryState.LOADED)
        await hass.async_block_till_done()
    assert issue(hass, ISSUE_FIRMWARE_READY) is None


async def test_unchanged_firmware_is_not_copied_again(hass: HomeAssistant, bundled, ota_folder):
    add_zha_entry(hass)
    write_ota(bundled / "daibee-0.2.0.zigbee", b"same")
    write_ota(ota_folder / "daibee-0.2.0.zigbee", b"same")
    with patch.object(daibee, "zha_devices", return_value=[]):
        await setup_daibee(hass, ota_folder)
    assert issue(hass, ISSUE_FIRMWARE_READY) is None


async def test_copy_disabled(hass: HomeAssistant, bundled, ota_folder):
    write_ota(bundled / "daibee-0.2.0.zigbee")
    await setup_daibee(hass, ota_folder, copy=False)
    assert not ota_folder.exists()


async def test_no_bundled_firmware_leaves_folder_alone(hass: HomeAssistant, bundled, ota_folder):
    write_ota(ota_folder / "daibee-0.1.0.zigbee")
    await setup_daibee(hass, ota_folder)
    assert (ota_folder / "daibee-0.1.0.zigbee").exists()


async def test_unload_removes_issues(hass: HomeAssistant, bundled, ota_folder):
    add_zha_entry(hass)
    write_ota(bundled / "daibee-0.2.0.zigbee")
    with patch.object(daibee, "zha_devices", return_value=[zha_device(make_zigpy_device())]):
        entry = await setup_daibee(hass, ota_folder)
    assert issue(hass, ISSUE_QUIRK_NOT_APPLIED) is not None
    assert issue(hass, ISSUE_FIRMWARE_READY) is not None
    assert await hass.config_entries.async_unload(entry.entry_id)
    assert issue(hass, ISSUE_QUIRK_NOT_APPLIED) is None
    assert issue(hass, ISSUE_FIRMWARE_READY) is None


async def test_options_flow_folder_only_needed_for_copy(hass: HomeAssistant, bundled, tmp_path):
    entry = await setup_daibee(hass, tmp_path / "first", copy=False)
    result = await hass.config_entries.options.async_init(entry.entry_id)
    result = await hass.config_entries.options.async_configure(
        result["flow_id"], {CONF_REGISTER_OTA: True, CONF_COPY_FIRMWARE: False, CONF_OTA_FOLDER: ""}
    )
    assert result["type"] is FlowResultType.CREATE_ENTRY
    assert entry.options == {CONF_REGISTER_OTA: True, CONF_COPY_FIRMWARE: False, CONF_OTA_FOLDER: "zigbee_ota"}
    await hass.async_block_till_done()


# --- firmware in ZHA's OTA manager (no YAML) -----------------------------------------------


def ota_manager():
    """A real zigpy OTA manager without its default (internet) providers."""
    import zigpy.config
    import zigpy.ota

    manager = zigpy.ota.OTA(zigpy.config.SCHEMA_OTA({}), MagicMock())
    manager._providers.clear()
    return manager


@pytest.fixture
def zha_ota(monkeypatch):
    """ZHA's current OTA manager; replace it (zha_ota.current = ...) to simulate a ZHA reload."""
    state = SimpleNamespace(current=ota_manager())
    monkeypatch.setattr(daibee_ota, "zha_ota_manager", lambda hass: state.current)
    return state


def daibee_providers(manager, folder):
    return [p for p in manager._providers if daibee_ota.is_daibee_provider(p, folder)]


async def test_provider_added_when_zha_is_running(hass: HomeAssistant, bundled, ota_folder, zha_ota):
    add_zha_entry(hass)
    write_ota(bundled / "daibee-0.2.0.zigbee")
    with patch.object(daibee, "zha_devices", return_value=[]):
        entry = await setup_daibee(hass, ota_folder, copy=False, register=None)  # default: on
    assert len(daibee_providers(zha_ota.current, bundled)) == 1
    assert issue(hass, ISSUE_OTA_UNAVAILABLE) is None
    assert issue(hass, ISSUE_FIRMWARE_READY) is None

    assert await hass.config_entries.async_unload(entry.entry_id)
    assert daibee_providers(zha_ota.current, bundled) == []


async def test_provider_added_when_zha_loads_later_and_after_reload(
    hass: HomeAssistant, bundled, ota_folder, zha_ota
):
    zha = add_zha_entry(hass, ConfigEntryState.NOT_LOADED)
    with patch.object(daibee, "zha_devices", return_value=[]):
        await setup_daibee(hass, ota_folder, copy=False, register=True)
        assert daibee_providers(zha_ota.current, bundled) == []  # no ZHA yet

        zha.mock_state(hass, ConfigEntryState.LOADED)
        await hass.async_block_till_done()
        first = zha_ota.current
        assert len(daibee_providers(first, bundled)) == 1

        zha.mock_state(hass, ConfigEntryState.LOADED)  # state event again: no duplicate
        await hass.async_block_till_done()
        assert len(daibee_providers(first, bundled)) == 1

        # A ZHA reload creates a new OTA manager, which needs the provider again.
        zha.mock_state(hass, ConfigEntryState.NOT_LOADED)
        zha_ota.current = ota_manager()
        zha.mock_state(hass, ConfigEntryState.LOADED)
        await hass.async_block_till_done()
    assert len(daibee_providers(zha_ota.current, bundled)) == 1


async def test_registered_provider_needs_no_reload_for_copied_firmware(
    hass: HomeAssistant, bundled, ota_folder, zha_ota
):
    add_zha_entry(hass)
    write_ota(bundled / "daibee-0.2.0.zigbee")
    with patch.object(daibee, "zha_devices", return_value=[]):
        await setup_daibee(hass, ota_folder, copy=True, register=True)
    assert (ota_folder / "daibee-0.2.0.zigbee").is_file()  # copy still made
    assert issue(hass, ISSUE_FIRMWARE_READY) is None       # but ZHA reads the bundled folder


async def test_register_disabled(hass: HomeAssistant, bundled, ota_folder, zha_ota):
    add_zha_entry(hass)
    with patch.object(daibee, "zha_devices", return_value=[]):
        await setup_daibee(hass, ota_folder, copy=False, register=False)
    assert zha_ota.current._providers == []
    assert issue(hass, ISSUE_OTA_UNAVAILABLE) is None


async def test_ota_unavailable_issue(hass: HomeAssistant, bundled, ota_folder, monkeypatch):
    zha = add_zha_entry(hass)
    error = daibee_ota.OtaUnavailable("OTA updates are switched off in ZHA's configuration")
    monkeypatch.setattr(daibee_ota, "zha_ota_manager", MagicMock(side_effect=error))
    with patch.object(daibee, "zha_devices", return_value=[]):
        await setup_daibee(hass, ota_folder, copy=False, register=True)
        found = issue(hass, ISSUE_OTA_UNAVAILABLE)
        assert found is not None
        assert "switched off" in found.translation_placeholders["error"]

        manager = ota_manager()
        monkeypatch.setattr(daibee_ota, "zha_ota_manager", lambda hass: manager)
        zha.mock_state(hass, ConfigEntryState.LOADED)  # e.g. after fixing the config and reloading ZHA
        await hass.async_block_till_done()
    assert issue(hass, ISSUE_OTA_UNAVAILABLE) is None
    assert len(daibee_providers(manager, bundled)) == 1


async def test_zha_ota_manager_reads_gateway(hass: HomeAssistant):
    gateway = SimpleNamespace(application_controller=SimpleNamespace(ota="the manager"))
    with patch("homeassistant.components.zha.helpers.get_zha_gateway", return_value=gateway):
        assert daibee_ota.zha_ota_manager(hass) == "the manager"
    with patch("homeassistant.components.zha.helpers.get_zha_gateway", side_effect=ValueError("no gateway")):
        with pytest.raises(daibee_ota.OtaUnavailable, match="no gateway"):
            daibee_ota.zha_ota_manager(hass)
