#!/usr/bin/env bash
# Build a Zigbee OTA file (.zigbee) from the current build for ZHA's local OTA folder.
# Usage: tools/make_ota.sh            (after `idf.py build`)
set -euo pipefail
cd "$(dirname "$0")/.."

cfg() { grep -E "^$1=" sdkconfig | cut -d= -f2; }

MANUF=$(cfg CONFIG_DAIBEE_MANUF_CODE)
TYPE=$(cfg CONFIG_DAIBEE_OTA_IMAGE_TYPE)
VERSION=$(cfg CONFIG_DAIBEE_OTA_FILE_VERSION)

mkdir -p build/ota
cd build/ota
python3 ../../tools/image_builder_tool.py -m "$MANUF" -i "$TYPE" -v "$VERSION" -g "DaiBee" --tag 0x0000 ../daibee.bin
echo
echo "Copy the .zigbee file above into the ZHA OTA folder (e.g. /config/zigbee_ota) on Home Assistant."
