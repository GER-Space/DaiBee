"""Make ZHA offer the DaiBee firmware that comes with the integration, without YAML.

ZHA only reads its OTA providers from configuration.yaml (zha: zigpy_config: ota:),
and only when it starts. Instead of asking the user to edit that, the integration
adds a zigpy "advanced" file provider for its own firmware folder to ZHA's running
OTA manager, limited to DaiBee devices (manufacturer code 0x131B). It is added again
whenever ZHA (re)loads, because a reload creates a new OTA manager.

zigpy has no public API for adding a provider at runtime, so this uses the OTA
manager's provider list (OTA._providers). It is the same list zigpy fills from the
YAML config and has been stable from zigpy 0.87 to 2.x; if it changes, the integration
raises a repair issue and the YAML method from the README still works.
"""

from __future__ import annotations

import importlib
import logging
from pathlib import Path
from typing import Any

from .const import MANUFACTURER_CODE, ZHA_DOMAIN

_LOGGER = logging.getLogger(__name__)


class OtaUnavailable(Exception):
    """ZHA's OTA manager cannot take the DaiBee provider (reason in the message)."""


def zha_ota_manager(hass: Any) -> Any:
    """The running ZHA's zigpy OTA manager. Raises OtaUnavailable."""
    try:
        helpers = importlib.import_module(f"homeassistant.components.{ZHA_DOMAIN}.helpers")
        return helpers.get_zha_gateway(hass).application_controller.ota
    except (ImportError, AttributeError, ValueError) as err:
        raise OtaUnavailable(f"ZHA's OTA manager is not reachable ({err!r})") from err


def add_provider(ota: Any, folder: Path) -> Any:
    """Add a file provider for `folder` (DaiBee devices only) unless it is there already.

    Returns the provider. Raises OtaUnavailable if the OTA manager cannot take it.
    """
    try:
        from zigpy.config import CONF_OTA_ENABLED
        from zigpy.ota.providers import AdvancedFileProvider

        providers: list = ota._providers
        enabled = ota._config.get(CONF_OTA_ENABLED, True)
    except (ImportError, AttributeError) as err:
        raise OtaUnavailable(f"this zigpy version does not allow adding a provider ({err!r})") from err
    if not enabled:
        raise OtaUnavailable("OTA updates are switched off in ZHA's configuration (zigpy_config: ota: enabled: false)")

    for provider in providers:
        if is_daibee_provider(provider, folder):
            return provider
    provider = AdvancedFileProvider(path=folder, manufacturer_ids=[MANUFACTURER_CODE])
    providers.append(provider)
    return provider


def remove_provider(ota: Any, provider: Any) -> None:
    """Remove a provider added by add_provider (no error if it is gone)."""
    try:
        ota._providers.remove(provider)
    except (AttributeError, ValueError):
        pass


def is_daibee_provider(provider: Any, folder: Path) -> bool:
    """True for the provider add_provider creates for `folder`."""
    try:
        from zigpy.ota.providers import AdvancedFileProvider
    except ImportError:
        return False
    return (
        type(provider) is AdvancedFileProvider
        and Path(provider.path) == folder
        and tuple(getattr(provider, "manufacturer_ids", ())) == (MANUFACTURER_CODE,)
    )
