#!/usr/bin/env bash
# Release build of the DaiBee firmware (S21 backend). Runs inside an ESP-IDF
# environment (e.g. the espressif/idf container in GitHub Actions).
#
#   tools/ci_build.sh <version>        e.g. tools/ci_build.sh 0.2.0
#
# Output in build/release/:
#   daibee-<version>.zigbee     OTA file for ZHA
#   daibee-<version>-full.bin   complete image, flash at 0x0 (first install)
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION="${1:?usage: tools/ci_build.sh <major.minor.patch>}"
if ! [[ "$VERSION" =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$ ]]; then
    echo "version must be major.minor.patch, got '$VERSION'" >&2
    exit 1
fi
MAJOR=${BASH_REMATCH[1]} MINOR=${BASH_REMATCH[2]} PATCH=${BASH_REMATCH[3]}
if (( MAJOR > 255 || MINOR > 255 || PATCH > 255 )); then
    echo "version parts must be 0..255" >&2
    exit 1
fi
# OTA file version: 0x00MMmmpp, so every release is higher than the one before.
OTA_VERSION=$(printf '0x%08X' $(( (MAJOR << 16) | (MINOR << 8) | PATCH )))

cat > sdkconfig.release <<EOF
CONFIG_DAIBEE_AIRCON_S21=y
CONFIG_DAIBEE_OTA_FILE_VERSION=${OTA_VERSION}
EOF

rm -f sdkconfig
export DAIBEE_VERSION="$VERSION"
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.release" set-target esp32h2
idf.py build

grep -q '^CONFIG_DAIBEE_AIRCON_S21=y' sdkconfig || { echo "S21 backend not selected" >&2; exit 1; }
grep -q "^CONFIG_DAIBEE_OTA_FILE_VERSION=${OTA_VERSION}\$" sdkconfig || { echo "OTA version not set" >&2; exit 1; }

cfg() { grep -E "^$1=" sdkconfig | cut -d= -f2; }
MANUF=$(cfg CONFIG_DAIBEE_MANUF_CODE)
IMAGE_TYPE=$(cfg CONFIG_DAIBEE_OTA_IMAGE_TYPE)
OUT=build/release
rm -rf "$OUT"
mkdir -p "$OUT"
(
    cd "$OUT"
    python3 ../../tools/image_builder_tool.py -m "$MANUF" -i "$IMAGE_TYPE" \
        -v "$OTA_VERSION" -g "DaiBee $VERSION" --tag 0x0000 ../daibee.bin
    mv ./*-ota-file.zigbee "daibee-${VERSION}.zigbee"
)
(
    cd build
    # esptool 5 calls it merge-bin, older versions merge_bin
    python3 -m esptool --chip esp32h2 merge-bin -o "release/daibee-${VERSION}-full.bin" @flash_args 2>/dev/null ||
        python3 -m esptool --chip esp32h2 merge_bin -o "release/daibee-${VERSION}-full.bin" @flash_args
)
rm -f sdkconfig.release
ls -l "$OUT"
