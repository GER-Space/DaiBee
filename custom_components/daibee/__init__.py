"""DaiBee: Zigbee bridge for Daikin aircons with an S21 port.

This integration has no entities of its own. It
  * registers the DaiBee ZHA quirk (quirk.py), which adds fan speed, swing,
    powerful, econo, dry-out after cooling, self clean and extra sensors to DaiBee devices
    in ZHA,
  * makes ZHA offer the DaiBee firmware that comes with each release as an
    update: it adds its firmware folder to ZHA's OTA providers at runtime
    (ota.py), so no configuration.yaml change is needed, and
  * optionally copies the firmware into a folder, for a provider configured in
    YAML instead.

It never reloads ZHA itself. When ZHA has to be reloaded (DaiBee devices were
loaded before the quirk was registered, or new firmware was copied for a YAML
provider while ZHA was running), it raises a repair issue and the user reloads ZHA.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import hashlib
import importlib
import logging
import os
from pathlib import Path
import shutil
from typing import Any

from homeassistant.config_entries import ConfigEntry, ConfigEntryState
from homeassistant.core import HomeAssistant, callback
from homeassistant.helpers import device_registry as dr, issue_registry as ir

from . import ota
from .const import (
    CLUSTER_ID,
    CONF_COPY_FIRMWARE,
    CONF_OTA_FOLDER,
    CONF_REGISTER_OTA,
    DEFAULT_COPY_FIRMWARE,
    DEFAULT_OTA_FOLDER,
    DEFAULT_REGISTER_OTA,
    DOMAIN,
    FIRMWARE_GLOB,
    ISSUE_FIRMWARE_READY,
    ISSUE_OTA_UNAVAILABLE,
    ISSUE_QUIRK_NOT_APPLIED,
    ISSUE_QUIRK_UNAVAILABLE,
    MANUFACTURER,
    MODEL,
    QUIRK_CLUSTER_CLASS,
    ZHA_DOMAIN,
)

_LOGGER = logging.getLogger(__name__)

FIRMWARE_DIR = Path(__file__).parent / "firmware"


@dataclass
class DaiBeeRuntime:
    """State of a loaded DaiBee config entry."""

    quirk_error: str | None = None
    register_ota: bool = True
    # The provider added to ZHA's OTA manager, and that manager (a ZHA reload makes a new one).
    ota_provider: Any = None
    ota_manager: Any = None
    ota_error: str | None = None
    ota_folder: Path | None = None
    # Firmware files copied while ZHA was running; cleared when ZHA (re)loads.
    firmware_pending: list[str] = field(default_factory=list)


type DaiBeeConfigEntry = ConfigEntry[DaiBeeRuntime]


async def async_setup_entry(hass: HomeAssistant, entry: DaiBeeConfigEntry) -> bool:
    """Set up DaiBee."""
    runtime = DaiBeeRuntime()
    entry.runtime_data = runtime

    runtime.quirk_error = await hass.async_add_executor_job(register_quirk)
    if runtime.quirk_error:
        _LOGGER.error("DaiBee quirk not registered: %s", runtime.quirk_error)
        ir.async_create_issue(
            hass,
            DOMAIN,
            ISSUE_QUIRK_UNAVAILABLE,
            is_fixable=False,
            severity=ir.IssueSeverity.ERROR,
            translation_key=ISSUE_QUIRK_UNAVAILABLE,
            translation_placeholders={"error": runtime.quirk_error},
        )
    else:
        ir.async_delete_issue(hass, DOMAIN, ISSUE_QUIRK_UNAVAILABLE)

    runtime.register_ota = entry.options.get(CONF_REGISTER_OTA, DEFAULT_REGISTER_OTA)
    if entry.options.get(CONF_COPY_FIRMWARE, DEFAULT_COPY_FIRMWARE):
        runtime.ota_folder = Path(hass.config.path(entry.options.get(CONF_OTA_FOLDER, DEFAULT_OTA_FOLDER)))
        try:
            copied = await hass.async_add_executor_job(sync_firmware, FIRMWARE_DIR, runtime.ota_folder)
        except OSError as err:
            _LOGGER.error("Could not copy DaiBee firmware to %s: %s", runtime.ota_folder, err)
            copied = []
        if copied:
            _LOGGER.info("Copied DaiBee firmware %s to %s", ", ".join(copied), runtime.ota_folder)
            # ZHA reads the OTA folder lazily and caches it for a day. If ZHA is
            # already running it may have read it before the copy.
            if zha_loaded(hass):
                runtime.firmware_pending = copied

    @callback
    def _zha_state_changed() -> None:
        if zha_loaded(hass):
            runtime.firmware_pending = []  # a fresh ZHA reads the OTA folder again
            sync_ota_provider(hass, entry)
            update_issues(hass, entry)

    for zha_entry in hass.config_entries.async_entries(ZHA_DOMAIN):
        entry.async_on_unload(zha_entry.async_on_state_change(_zha_state_changed))

    sync_ota_provider(hass, entry)
    update_issues(hass, entry)
    entry.async_on_unload(entry.add_update_listener(_async_options_updated))
    return True


async def async_unload_entry(hass: HomeAssistant, entry: DaiBeeConfigEntry) -> bool:
    """Unload DaiBee. The quirk stays registered until Home Assistant restarts."""
    runtime = entry.runtime_data
    if runtime.ota_provider is not None:
        ota.remove_provider(runtime.ota_manager, runtime.ota_provider)
        runtime.ota_provider = runtime.ota_manager = None
    for issue in (ISSUE_QUIRK_NOT_APPLIED, ISSUE_FIRMWARE_READY, ISSUE_QUIRK_UNAVAILABLE, ISSUE_OTA_UNAVAILABLE):
        ir.async_delete_issue(hass, DOMAIN, issue)
    return True


async def _async_options_updated(hass: HomeAssistant, entry: DaiBeeConfigEntry) -> None:
    await hass.config_entries.async_reload(entry.entry_id)


# --- quirk ---------------------------------------------------------------------------


def register_quirk() -> str | None:
    """Import quirk.py; importing it registers the quirk. Returns an error text or None."""
    try:
        importlib.import_module(f"{__package__}.quirk")
    except ImportError as err:  # ZHA's libraries are not installed
        return str(err)
    return None


def zha_loaded(hass: HomeAssistant) -> bool:
    """True if a ZHA config entry is loaded."""
    return any(e.state is ConfigEntryState.LOADED for e in hass.config_entries.async_entries(ZHA_DOMAIN))


def zha_devices(hass: HomeAssistant) -> list[Any] | None:
    """ZHA's device objects, or None if they cannot be read.

    ZHA is imported by name on purpose: a manifest dependency on ZHA would make
    Home Assistant set up ZHA first, before the quirk is registered.
    """
    try:
        helpers = importlib.import_module(f"homeassistant.components.{ZHA_DOMAIN}.helpers")
        return list(helpers.get_zha_gateway(hass).devices.values())
    except (ImportError, AttributeError, ValueError) as err:
        _LOGGER.debug("Cannot read ZHA devices: %r", err)
        return None


def has_quirk(zigpy_device: Any) -> bool:
    """True if the quirk was applied to this zigpy device."""
    endpoint = zigpy_device.endpoints.get(1)
    cluster = endpoint.in_clusters.get(CLUSTER_ID) if endpoint is not None else None
    return cluster is not None and type(cluster).__name__ == QUIRK_CLUSTER_CLASS


def daibee_devices_without_quirk(hass: HomeAssistant) -> list[str]:
    """Names of DaiBee devices ZHA loaded without the quirk."""
    devices = zha_devices(hass)
    if devices is None:
        return []
    registry = dr.async_get(hass)
    names = []
    for device in devices:
        try:
            if device.manufacturer != MANUFACTURER or device.model != MODEL or has_quirk(device.device):
                continue
            entry = registry.async_get_device(identifiers={(ZHA_DOMAIN, str(device.ieee))})
        except AttributeError as err:
            _LOGGER.debug("Unexpected ZHA device object: %r", err)
            continue
        names.append((entry and (entry.name_by_user or entry.name)) or str(device.ieee))
    return sorted(names)


@callback
def update_issues(hass: HomeAssistant, entry: DaiBeeConfigEntry) -> None:
    """Raise or clear the "reload ZHA" repair issues."""
    runtime = entry.runtime_data

    missing = [] if runtime.quirk_error or not zha_loaded(hass) else daibee_devices_without_quirk(hass)
    if missing:
        ir.async_create_issue(
            hass,
            DOMAIN,
            ISSUE_QUIRK_NOT_APPLIED,
            is_fixable=False,
            severity=ir.IssueSeverity.WARNING,
            translation_key=ISSUE_QUIRK_NOT_APPLIED,
            translation_placeholders={"devices": ", ".join(missing)},
        )
    else:
        ir.async_delete_issue(hass, DOMAIN, ISSUE_QUIRK_NOT_APPLIED)

    if runtime.ota_error:
        ir.async_create_issue(
            hass,
            DOMAIN,
            ISSUE_OTA_UNAVAILABLE,
            is_fixable=False,
            severity=ir.IssueSeverity.WARNING,
            translation_key=ISSUE_OTA_UNAVAILABLE,
            translation_placeholders={"error": runtime.ota_error},
        )
    else:
        ir.async_delete_issue(hass, DOMAIN, ISSUE_OTA_UNAVAILABLE)

    # A copy for a YAML provider needs a ZHA reload; the registered provider reads the
    # bundled folder itself, so it doesn't.
    if runtime.firmware_pending and runtime.ota_provider is None:
        ir.async_create_issue(
            hass,
            DOMAIN,
            ISSUE_FIRMWARE_READY,
            is_fixable=False,
            severity=ir.IssueSeverity.WARNING,
            translation_key=ISSUE_FIRMWARE_READY,
            translation_placeholders={
                "files": ", ".join(runtime.firmware_pending),
                "folder": str(runtime.ota_folder),
            },
        )
    else:
        ir.async_delete_issue(hass, DOMAIN, ISSUE_FIRMWARE_READY)


# --- firmware -------------------------------------------------------------------------


@callback
def sync_ota_provider(hass: HomeAssistant, entry: DaiBeeConfigEntry) -> None:
    """Add the bundled firmware folder to the running ZHA's OTA providers (once per ZHA load)."""
    runtime = entry.runtime_data
    if not runtime.register_ota or not zha_loaded(hass):
        return
    try:
        manager = ota.zha_ota_manager(hass)
        if runtime.ota_provider is not None and manager is runtime.ota_manager:
            return  # this ZHA has it already
        runtime.ota_provider = ota.add_provider(manager, FIRMWARE_DIR)
        runtime.ota_manager = manager
        runtime.ota_error = None
        _LOGGER.info("ZHA offers DaiBee firmware updates from %s", FIRMWARE_DIR)
    except ota.OtaUnavailable as err:
        runtime.ota_provider = runtime.ota_manager = None
        runtime.ota_error = str(err)
        _LOGGER.warning("DaiBee firmware updates not offered in ZHA: %s", err)


def _sha1(path: Path) -> str:
    return hashlib.sha1(path.read_bytes()).hexdigest()


def sync_firmware(source: Path, dest: Path) -> list[str]:
    """Copy bundled DaiBee OTA files to the OTA folder.

    Returns the names of files that were new or changed. Older DaiBee files in the
    folder (same name pattern, not bundled any more) are removed; other files are
    left alone. Files are written under a temporary name and then renamed, so ZHA
    never reads a half-written image.
    """
    bundled = sorted(source.glob(FIRMWARE_GLOB))
    if not bundled:
        return []
    dest.mkdir(parents=True, exist_ok=True)

    copied = []
    for src in bundled:
        target = dest / src.name
        if target.is_file() and _sha1(target) == _sha1(src):
            continue
        tmp = dest / f".{src.name}.tmp"
        shutil.copyfile(src, tmp)
        os.replace(tmp, target)
        copied.append(src.name)

    names = {p.name for p in bundled}
    for old in dest.glob(FIRMWARE_GLOB):
        if old.name not in names:
            _LOGGER.info("Removing old DaiBee firmware %s", old)
            old.unlink()
    return copied
