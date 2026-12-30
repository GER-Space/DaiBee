# Bundled firmware

Release builds put the DaiBee OTA files here: `daibee-<version>.zigbee` for
ESP32-H2 dev boards and `daibee-c6-<version>.zigbee` for the DaiBee board
(ESP32-C6). They have different OTA image types, so each device only gets its own. The
integration adds this folder to ZHA's update sources (for DaiBee devices only),
so ZHA offers the files as updates; optionally it also copies them to a folder for
a YAML-configured OTA provider. In the
git repository this folder only holds this file.
