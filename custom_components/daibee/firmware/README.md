# Bundled firmware

Release builds put the DaiBee OTA file (`daibee-<version>.zigbee`) here. The
integration adds this folder to ZHA's update sources (for DaiBee devices only),
so ZHA offers the file as an update; optionally it also copies it to a folder for
a YAML-configured OTA provider. In the
git repository this folder only holds this file.
