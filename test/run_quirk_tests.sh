#!/usr/bin/env bash
# Tests for the ZHA quirk zha/daibee.py against the installed zigpy / zha / zha-quirks.
# Needs: pip install zha zha-quirks pytest pytest-asyncio
set -euo pipefail
cd "$(dirname "$0")/.."
python3 -m pytest -q -p no:cacheprovider test/zha "$@"
