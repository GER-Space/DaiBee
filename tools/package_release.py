#!/usr/bin/env python3
"""Package a DaiBee release after tools/ci_build.sh.

    python3 tools/package_release.py <version>

Writes dist/:
  daibee.zip                 HACS download: custom_components/daibee with the
                             OTA file in firmware/ and the version in manifest.json
  daibee-<version>.zigbee    OTA file (for manual installs)
  daibee-<version>-full.bin  complete image for the first flash at 0x0
"""

from __future__ import annotations

import json
import re
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INTEGRATION = ROOT / "custom_components" / "daibee"
RELEASE = ROOT / "build" / "release"
DIST = ROOT / "dist"


def main() -> int:
    if len(sys.argv) != 2 or not re.fullmatch(r"\d+\.\d+\.\d+", sys.argv[1]):
        print(__doc__)
        return 2
    version = sys.argv[1]
    ota = RELEASE / f"daibee-{version}.zigbee"
    full = RELEASE / f"daibee-{version}-full.bin"
    for path in (ota, full):
        if not path.is_file():
            print(f"missing {path}; run tools/ci_build.sh {version} first")
            return 1

    if DIST.exists():
        shutil.rmtree(DIST)
    DIST.mkdir()

    manifest = json.loads((INTEGRATION / "manifest.json").read_text())
    manifest["version"] = version

    with zipfile.ZipFile(DIST / "daibee.zip", "w", zipfile.ZIP_DEFLATED) as z:
        for path in sorted(INTEGRATION.rglob("*")):
            rel = path.relative_to(INTEGRATION)
            if path.is_dir() or "__pycache__" in rel.parts:
                continue
            if rel.parts[0] == "firmware" and path.suffix == ".zigbee":
                continue  # only the firmware of this release
            if rel.as_posix() == "manifest.json":
                z.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")
            else:
                z.write(path, rel.as_posix())
        z.write(ota, f"firmware/{ota.name}")

    shutil.copy2(ota, DIST / ota.name)
    shutil.copy2(full, DIST / full.name)

    with zipfile.ZipFile(DIST / "daibee.zip") as z:
        for name in z.namelist():
            print("  daibee.zip:", name)
    for path in sorted(DIST.iterdir()):
        print(f"{path.name:32} {path.stat().st_size:>9} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
