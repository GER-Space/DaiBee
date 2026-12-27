"""Constants for the DaiBee integration."""

from __future__ import annotations

DOMAIN = "daibee"
ZHA_DOMAIN = "zha"

# Device signature (must match the firmware and quirk.py)
MANUFACTURER = "DaiBee"
MODEL = "S21"
MANUFACTURER_CODE = 0x131B  # node descriptor and OTA image header
CLUSTER_ID = 0xFC00
QUIRK_CLUSTER_CLASS = "DaiBeeCluster"

# Options
CONF_REGISTER_OTA = "register_ota_provider"  # offer the bundled firmware in ZHA, no YAML
CONF_COPY_FIRMWARE = "copy_firmware"  # copy it to a folder for a YAML-configured provider
CONF_OTA_FOLDER = "ota_folder"
DEFAULT_REGISTER_OTA = True
DEFAULT_COPY_FIRMWARE = False
DEFAULT_OTA_FOLDER = "zigbee_ota"  # relative to the config directory

# Firmware bundled with a release (custom_components/daibee/firmware/)
FIRMWARE_GLOB = "daibee-*.zigbee"

# Repair issues
ISSUE_QUIRK_NOT_APPLIED = "quirk_not_applied"
ISSUE_FIRMWARE_READY = "firmware_ready"
ISSUE_QUIRK_UNAVAILABLE = "quirk_unavailable"
ISSUE_OTA_UNAVAILABLE = "ota_unavailable"
