"""Config flow for DaiBee."""

from __future__ import annotations

from typing import Any

import voluptuous as vol

from homeassistant.config_entries import ConfigEntry, ConfigFlow, ConfigFlowResult, OptionsFlow
from homeassistant.core import callback

from .const import (
    CONF_COPY_FIRMWARE,
    CONF_OTA_FOLDER,
    CONF_REGISTER_OTA,
    DEFAULT_COPY_FIRMWARE,
    DEFAULT_OTA_FOLDER,
    DEFAULT_REGISTER_OTA,
    DOMAIN,
)

DEFAULT_OPTIONS = {
    CONF_REGISTER_OTA: DEFAULT_REGISTER_OTA,
    CONF_COPY_FIRMWARE: DEFAULT_COPY_FIRMWARE,
    CONF_OTA_FOLDER: DEFAULT_OTA_FOLDER,
}


class DaiBeeConfigFlow(ConfigFlow, domain=DOMAIN):
    """One DaiBee entry per Home Assistant; it covers all DaiBee devices."""

    VERSION = 1

    async def async_step_user(self, user_input: dict[str, Any] | None = None) -> ConfigFlowResult:
        """Confirm adding DaiBee."""
        if self._async_current_entries():
            return self.async_abort(reason="single_instance_allowed")
        if user_input is not None:
            return self.async_create_entry(title="DaiBee", data={}, options=dict(DEFAULT_OPTIONS))
        return self.async_show_form(step_id="user")

    @staticmethod
    @callback
    def async_get_options_flow(config_entry: ConfigEntry) -> DaiBeeOptionsFlow:
        """Options: firmware updates."""
        return DaiBeeOptionsFlow()


class DaiBeeOptionsFlow(OptionsFlow):
    """Firmware update options."""

    async def async_step_init(self, user_input: dict[str, Any] | None = None) -> ConfigFlowResult:
        """Edit the options."""
        if user_input is not None:
            folder = user_input.get(CONF_OTA_FOLDER, "").strip()
            if user_input[CONF_COPY_FIRMWARE] and not folder:
                return self._show(user_input, {CONF_OTA_FOLDER: "folder_required"})
            return self.async_create_entry(data={**user_input, CONF_OTA_FOLDER: folder or DEFAULT_OTA_FOLDER})
        return self._show({**DEFAULT_OPTIONS, **self.config_entry.options}, {})

    def _show(self, values: dict[str, Any], errors: dict[str, str]) -> ConfigFlowResult:
        schema = vol.Schema(
            {
                vol.Required(CONF_REGISTER_OTA): bool,
                vol.Required(CONF_COPY_FIRMWARE): bool,
                vol.Optional(CONF_OTA_FOLDER): str,
            }
        )
        return self.async_show_form(
            step_id="init",
            data_schema=self.add_suggested_values_to_schema(schema, values),
            errors=errors,
        )
