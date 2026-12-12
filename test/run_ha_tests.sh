#!/usr/bin/env bash
# Tests for the Home Assistant integration custom_components/daibee.
# Needs: pip install pytest-homeassistant-custom-component zha
#        (plus the requirements of HA's usb / homeassistant_hardware components, see .github/workflows/tests.yml)
set -euo pipefail
cd "$(dirname "$0")/.."
python3 -m pytest -c test/ha/pytest.ini --rootdir=. -q -p no:cacheprovider test/ha "$@"
