"""Constants for the DaiBee integration."""

from __future__ import annotations

DOMAIN = "daibee"
ZHA_DOMAIN = "zha"

# Device signature (must match the firmware and quirk.py)
MANUFACTURER = "DaiBee"
MODEL = "S21"
CLUSTER_ID = 0xFC00
QUIRK_CLUSTER_CLASS = "DaiBeeCluster"

# Options
CONF_COPY_FIRMWARE = "copy_firmware"
CONF_OTA_FOLDER = "ota_folder"
DEFAULT_COPY_FIRMWARE = True
DEFAULT_OTA_FOLDER = "zigbee_ota"  # relative to the config directory

# Firmware bundled with a release (custom_components/daibee/firmware/)
FIRMWARE_GLOB = "daibee-*.zigbee"

# Repair issues
ISSUE_QUIRK_NOT_APPLIED = "quirk_not_applied"
ISSUE_FIRMWARE_READY = "firmware_ready"
ISSUE_QUIRK_UNAVAILABLE = "quirk_unavailable"
