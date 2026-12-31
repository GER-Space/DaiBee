# DaiBee

Zigbee bridge for Daikin aircons with an S21 port, built on an ESP32-H2.
Shows up in Home Assistant (ZHA) as a climate entity, without a quirk.

```
aircon backend (fake / S21)  <->  Bridge  <->  ThermostatEp  <->  Zigbee router  <->  ZHA
```

Status of this version:

| Part | State |
|---|---|
| Zigbee router, pairing with ZHA, rejoin after reboot | done |
| Thermostat (0x0201): power/mode, setpoint, room/outdoor temp, running state | done; since 0.2.1 changes at the aircon (setpoint, mode, running state, fan mode) are reported to HA right away, tested with Faikout's simulator |
| Fan Control (0x0202): low / medium / high / auto | done |
| Zigbee OTA client (ZHA local folder), automatic rollback of bad images | done, updates to 0.2.0 and 0.2.1 via ZHA tested on two boards (rollback not yet triggered) |
| BOOT button held 5 s: leave network and re-pair | done |
| Fake aircon backend for development | done |
| S21 link layer (UART 2400 8E2, framing, checksum escape, ACK/NAK) | done, tested on hardware against `tools/s21sim.py` and Faikout's simulator (USB-TTL adapter, level shifter) |
| S21 codec: power/mode/setpoint/fan, swing, powerful, econo, room/outdoor/coil temp, compressor | done, unit tested; tested against `tools/s21sim.py` and Faikout's simulator (all polled queries answered and decoded; `RG` is unknown there and dropped after 3 NAKs as designed); **not yet tried on a real Daikin unit** |
| DaiBee cluster 0xFC00 + ZHA quirk (fan speeds, swing, powerful, econo, sensors) | done, tested in Home Assistant with the simulator (both directions, reporting after Reconfigure); quirk tests against zha 0.0.80, 1.4.1 and 2.5.2 |
| Dry-out after cooling, smart dry-out, self clean program | done, unit tested and tested against `tools/s21sim.py`; **not yet tried on a real Daikin unit**, smart limits are first guesses (see below) |
| Home Assistant integration (HACS): registers the quirk, offers the firmware in ZHA (no YAML) | done, installed via HACS and used for the 0.2.0 OTA update in Home Assistant; tests with the HA test harness (HA 2026.2) |
| Release builds in GitHub Actions (firmware, OTA file, HACS zip) | done, releases 0.2.0 and 0.2.1 |

Built and tested to compile with **ESP-IDF v5.5.6** and **esp-zigbee-lib 2.1.1**.

## Project layout

```
main/
  main.cpp               startup and wiring
  Kconfig.projbuild      DaiBee settings (idf.py menuconfig -> DaiBee)
  ac/AcState.h           domain model (no Zigbee, no S21)
  ac/IAircon.h           backend interface: start(listener), submit(command)
  ac/FakeAircon.*        simulated aircon
  ac/S21Link.*           UART + S21 framing
  ac/S21Aircon.*         S21 backend; S21Codec namespace = port target
  bridge/Bridge.*        aircon events -> Zigbee task, ZCL writes -> aircon queue
  bridge/DryOut.*        dry-out after cooling (plain C++, host tested)
  zigbee/ZbDevice.*      stack start, commissioning, signal and ZCL callbacks
  zigbee/ThermostatEp.*  endpoint 1, mapping AcState <-> ZCL attributes
  zigbee/DaiBeeCluster.* DaiBee cluster 0xFC00: attribute ids and mapping
  zigbee/OtaClient.*     Zigbee OTA client
  util/ResetButton.*     long press -> factory reset
  util/RunHours.*        running-hours counters in NVS
  util/DryOutStore.*     dry-out settings and running dry-out in NVS
custom_components/daibee/  Home Assistant integration (HACS)
  quirk.py               ZHA quirk: entities for the DaiBee cluster
  firmware/              OTA file of the release (filled by the release build)
hacs.json                HACS settings (zip release)
tools/make_ota.sh        build the .zigbee OTA file for ZHA
tools/ci_build.sh        release build: firmware X.Y.Z, OTA file, full image
tools/package_release.py daibee.zip for HACS from the release build
tools/s21sim.py          S21 indoor unit simulator (Python + pyserial, Windows or Linux)
tools/s21sniff.py        listen to / query a real S21 port with a USB-TTL adapter
test/run_tests.sh        host unit tests: S21 codec, DaiBee cluster mapping, dry-out (g++ only)
test/run_quirk_tests.sh  tests for quirk.py (pip install zha zha-quirks pytest pytest-asyncio)
test/run_ha_tests.sh     tests for the integration (pytest-homeassistant-custom-component)
test/run_sim_tests.sh    firmware S21 code against the simulator over a pseudo-terminal (Linux/WSL)
```

Everything is event driven: the aircon backend runs in its own task and calls
the listener on state changes; the Bridge posts the new state into the Zigbee
task. Writes from ZHA become `AcCommand`s that are queued to the backend, so
UART timing never blocks the Zigbee stack.

## Build and flash

Recommended: WSL2 (Ubuntu) with bash, and `usbipd-win` to pass the board's USB
port into WSL (the same setup you need for the Faikout S21 simulator).

```bash
# once: ESP-IDF 5.5.6
git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git ~/esp-idf
~/esp-idf/install.sh esp32h2

# every shell
. ~/esp-idf/export.sh

# build (downloads esp-zigbee-lib from the ESP Component Registry on first build)
cd daibee
idf.py set-target esp32h2
idf.py build

# flash + log: use the board's "UART" USB port
idf.py -p /dev/ttyUSB0 erase-flash flash monitor
```

`erase-flash` is only needed the first time (clears old Zigbee network data).
Exit the monitor with `Ctrl+]`.

### Settings for own builds

`sdkconfig.defaults` holds the settings release builds use. An existing
`sdkconfig` is not updated when the defaults change: after pulling a new version
either delete `sdkconfig` (and run `idf.py set-target esp32h2` again) or set the
new options in `idf.py menuconfig` yourself.

| Setting | Where in `idf.py menuconfig` | Release builds |
|---|---|---|
| Aircon backend | DaiBee -> Aircon backend: **Daikin S21 over UART** or fake aircon | S21 |
| S21 UART, RX/TX GPIO, inversion, poll interval | DaiBee -> S21 UART | UART1, GPIO10/11, no inversion, 3 s |
| OTA file version (own OTA files must count up) | DaiBee -> Zigbee -> OTA file version | set from the release version |
| Factory reset button GPIO and hold time | DaiBee -> Factory reset button | GPIO9 (BOOT), 5 s |
| Log level (raw S21 frames at Debug) | Component config -> Log -> Log Level -> Default log verbosity | Info |
| CPU load for the diagnostics (firmware 0.3.0+) | Component config -> FreeRTOS -> Kernel -> **Enable FreeRTOS to collect run time stats** | on |

Without the run time stats the firmware works normally, only the CPU load
sensor in Home Assistant stays unknown. The release build adds the S21 backend
on top of `sdkconfig.defaults` (`sdkconfig.release`, written by
`tools/ci_build.sh`).

## Pair with ZHA

1. In Home Assistant: Settings -> Devices -> Zigbee -> Add device.
2. Power the board. The log shows `factory new, searching for a network to join`
   and then `joined network ...`.
3. ZHA interviews the device: manufacturer **DaiBee**, model **S21**.
   With the fake backend you get a climate entity whose room temperature moves
   slowly towards the setpoint while it is on.

To re-pair: remove the device in ZHA (it starts searching again by itself), or
hold the BOOT button for 5 seconds.

If joining only works next to the coordinator, open the ZHA page of a router
near the device and use **Add device via this device**.

## Home Assistant

The climate entity works without anything extra. The **DaiBee integration**
adds everything the standard clusters cannot express (fan speeds, swing,
powerful, econo, sensors) and brings firmware updates for the devices.

### Install with HACS

1. HACS -> three dots -> **Custom repositories** -> add
   `https://github.com/GER-Space/DaiBee`, type **Integration**.
2. Download **DaiBee** in HACS and restart Home Assistant.
3. Settings -> Devices & services -> **Add integration** -> **DaiBee**.

The integration registers the DaiBee ZHA quirk when Home Assistant starts. It
has no entities of its own; the new entities appear on the DaiBee devices in
ZHA. It never reloads ZHA by itself. When ZHA has to be reloaded, it shows a
**repair** (Settings -> System -> Repairs):

- **Reload ZHA for DaiBee**: ZHA loaded DaiBee devices before the quirk was
  registered. Reload ZHA (Devices & services -> Zigbee Home Automation -> three
  dots -> Reload) or restart Home Assistant.
- **New DaiBee firmware ready**: only with the optional firmware copy for a
  YAML provider (see below): new firmware was copied while ZHA was running.
  Reload ZHA to offer it now (otherwise ZHA reads the folder again within a day).
- **DaiBee firmware updates not offered in ZHA**: the integration could not add
  its firmware to ZHA's update sources (the repair says why, e.g. OTA switched
  off in ZHA's configuration). Use the YAML method below as a workaround.

The first two disappear on their own once ZHA has been reloaded. If the
entities still do not appear after a reload, remove the device in ZHA and pair
it again, so ZHA sets up reporting for the new attributes.

Options (Devices & services -> DaiBee -> Configure):

- **Offer DaiBee firmware updates in ZHA** (default on): see
  [OTA updates via ZHA](#ota-updates-via-zha). No `configuration.yaml` change.
- **Also copy the firmware to a folder** (default off) and the folder (default
  `zigbee_ota` in the config directory): only for a ZHA OTA provider you set up
  in YAML yourself.

Requires Home Assistant 2025.3 or newer. The integration icon shows from 2026.3.

### Without HACS

Copy `custom_components/daibee` to `/config/custom_components/daibee` and
restart. Or use only the quirk: set `custom_quirks_path` under `zha:` in
`configuration.yaml` and copy `custom_components/daibee/quirk.py` there as
`daibee.py`. Use the integration or the plain quirk, not both.

Entities on the DaiBee device page:

| Entity | Type | Values |
|---|---|---|
| Mode | select | Off, Auto, Cool, Heat, Dry, Fan only (ZHA's climate entity offers only off, auto, cool and heat) |
| Fan speed | select | Auto, Quiet, Speed 1 .. Speed 5 |
| Swing | select | Off, Vertical, Horizontal, Both |
| Powerful | switch | |
| Econo | switch | |
| Outdoor temperature | sensor | °C |
| Coil temperature | sensor (diagnostic) | °C |
| Compressor frequency | sensor (diagnostic) | Hz |
| Running hours | sensor | hours the unit was switched on, kept by the board |
| Reset running hours | button (config) | sets Running hours to 0, e.g. after cleaning the filter |
| Compressor hours | sensor (diagnostic) | hours the compressor ran, kept by the board |
| Reset compressor hours | button (config) | sets Compressor hours to 0 |
| Dry-out after cooling | switch (config) | on/off, default off, kept by the board |
| Dry-out time | number (config) | 10 .. 180 min, default 60, kept by the board |
| Dry-out active | binary sensor | the board runs a dry-out right now |
| Aircon connected | binary sensor (diagnostic) | S21 link answers |
| Free memory | sensor (diagnostic) | bytes of free heap on the board |
| Lowest free memory | sensor (diagnostic) | lowest free heap since the last restart |
| CPU load | sensor (diagnostic) | % over the last minute |
| Uptime | sensor (diagnostic) | seconds since the last restart |
| Last restart reason | sensor (diagnostic) | Power on, External, Software, Crash, Watchdog, Brownout, Other |

ZHA sets up reporting for these attributes when the device is paired with the
quirk active.

Since firmware 0.2.1 the thermostat's setpoints, system mode and running state
and the fan mode are reported too (the ZCL spec marks them as not reportable,
so before that HA only saw changes made from HA). After updating a device from
0.2.0, click **Reconfigure** on its ZHA device page once. Changes are reported at once; after pairing it can take up to
5 minutes until every value has been reported for the first time.

The quirk works with both quirk layouts (`zhaquirks.builder` in current Home
Assistant, `zigpy.quirks.v2` in older versions).

After updating to 0.3.0 (running hours, board diagnostics), 0.4.0 (dry-out
after cooling) or 0.5.0 (smart dry-out, self clean), click **Reconfigure** on
the device page once more so ZHA sets up reporting for the new attributes.

### Dry-out after cooling

Cooling leaves the indoor coil and the drain pan wet; if the unit just stops,
they stay wet and mould grows. With **Dry-out after cooling** switched on
(firmware 0.4.0 and newer), the board runs the fan for a while after cooling:

1. The unit goes from on to off after **cool** or **dry**, or **auto** while the
   compressor was cooling, and it cooled for at least **5 minutes**. The board
   sees this in the polled state, so switching off with the IR remote, the
   unit's off timer or HA all count.
2. The board switches the unit back on in **fan only** at **low** speed
   ("Dry-out active" turns on).
3. After **Dry-out time** (default 60 min) it switches the unit off and puts
   back the **mode, setpoint and fan speed** from before, so the next start
   doesn't come up in fan only.

Rules:

- **Any change during the dry-out cancels it**, from the remote or from HA:
  power, mode, setpoint, fan speed, swing, powerful or econo. Whatever you set
  is left as it is.
- **Off means off.** Switching off during the dry-out (remote, off timer or HA)
  keeps the unit off, puts back the settings, and never starts a new dry-out.
- Switching the feature off during a dry-out ends it at once (off + settings
  back).
- **No answer from the aircon, no trigger.** A switch-off the board only finds
  out about after the S21 link was down doesn't start a dry-out. A dry-out
  that is running when the link drops ends when the link is back (at once, if
  the time ran out meanwhile).
- **Restart or power cut:** the board keeps the running dry-out (settings to
  put back, remaining time rounded up to 5 minutes) in flash. After a restart
  it continues for the remaining time if the unit is still in fan only. If the
  unit is off but still set to fan only (Daikin units can come back like that
  after a power cut), the board puts the settings back and leaves it off. If
  anything else is set, it drops the dry-out.
- If the unit doesn't show fan only within a minute, the dry-out is dropped;
  if it keeps running after "off", the board sends "off" up to 3 times, 30 s
  apart.

During a dry-out the climate entity and the Mode select show **Fan only**;
that is the unit's real state.

#### Smart dry-out

With **Smart dry-out** switched on (firmware 0.5.0 and newer, default off),
the dry-out ends when the coil is dry instead of after a fixed time:

- It ends once the **coil temperature** has stayed **within 1.0 °C of the room
  temperature** (or above it) for **10 minutes** without a break. If it drops
  back below, the 10 minutes start again. The room warms up during drying too,
  so it is always compared with the current room temperature.
- It never ends before **15 minutes** of drying.
- **Dry-out time** becomes the maximum. If it is shorter than 15 minutes, the
  dry-out time wins.
- Without a coil or room temperature it runs on the timer, as before.
- After a link loss or a restart the 10 minutes start again (the time already
  dried still counts for the 15 minutes).

Why not "coil = room": a wet coil stays near the wet-bulb temperature, which in
humid air is only 2–4 °C below the room, so the margin is small. The sensor
also measures one spot; the drain pan and fan wheel can still be wet, hence
the settle time and the minimum.

The limits are first values, checked against two runs of Daikin's own
programs on an FTKC25 (cloud readings every ~10 min): the coil came within
1 °C of the room after 20–25 min of drying, so the rule gives about 30 min,
like Daikin's automatic coil clean. To tune them, record the **Coil
temperature** sensor during a few timer-based dry-outs.

On units with Daikin's own automatic coil clean (runs after every switch-off),
use either that or DaiBee's dry-out, not both.

### Self clean

For units without a built-in coil clean (firmware 0.5.0 and newer). Normal use
often doesn't run long enough to get the coil really cold and wet; the
program does it on purpose, so the condensate rinses the coil, and then dries
it. Start it with the **Self clean** switch; **Self clean status** shows
*idle*, *cooling* or *drying*. Switching it off stops the program.

1. The board remembers mode, setpoint and fan speed.
2. **Cold phase:** cool at **18 °C** with **low** fan for **60 minutes**.
3. **Dry phase:** fan only, low. With **Smart dry-out** on it ends when the coil
   is dry (dry-out time as the maximum), otherwise after the **Dry-out time**.
   This runs even if "Dry-out after cooling" is off.
4. Switch off and put back mode, setpoint and fan speed.

Rules:

- **Any change cancels it**, from the remote or HA, like the dry-out; whatever
  you set stays. **Off means off:** switching off keeps the unit off and puts
  the settings back. A normal dry-out never starts on top of the program, nor
  after switching it off during the program.
- The cold phase ends **on time**, also when the room reaches 18 °C and the
  compressor stops, and also across a link loss (the end time keeps counting;
  the dry phase starts once the aircon answers again).
- **Restart or power cut:** the cold phase is never resumed. If the unit is
  still on (cooling at 18 °C or in fan only), the board goes on with drying;
  if it is off, it stays off and the settings are put back. Anything else set
  meanwhile: the program is dropped.
- Starting it during a dry-out takes the dry-out over (its settings are the
  ones put back at the end). It needs the aircon connected; otherwise the
  switch goes back to off.
- The unit's own **freeze protection** stays in charge of the coil.

For comparison, Daikin's own coil clean on an FTKC25 took about 93 minutes:
60–70 minutes with the compressor at 66 Hz (coil down to about 9 °C), then
25–30 minutes of fan only, then the unit switched itself off.

### Running hours and filter cleaning reminder

The S21 port has no operating hours or filter sign, so DaiBee counts them itself
(firmware 0.3.0 and newer): **Running hours** grows while the unit is switched on
(the indoor fan runs, which is what clogs the filter), **Compressor hours** while
the compressor runs. Nothing is counted while the aircon does not answer. The
board saves both counters every 10 minutes, so a restart or power cut loses at
most 10 minutes.

A cleaning reminder in HA, as an automation (adjust the entity ids and the
interval; Daikin's manuals suggest cleaning the filter about every two weeks
of use):

```yaml
alias: Bedroom aircon filter cleaning
triggers:
  - trigger: numeric_state
    entity_id: sensor.bedroom_aircon_running_hours
    above: 250
actions:
  - action: persistent_notification.create
    data:
      title: Aircon filter
      message: >-
        The bedroom aircon ran {{ states('sensor.bedroom_aircon_running_hours') }} hours
        since the last cleaning. Clean the filter, then press "Reset running hours".
```

To start from a known value instead of 0, write the hours to attribute `0x0030`
(`compressor_hours`: `0x0031`) with **Manage Zigbee device → Clusters →
DaiBeeCluster** on the device page (manufacturer code `0x131B`).

### Board diagnostics

The board values (memory, CPU load, uptime, restart reason) come with firmware
0.3.0. The board samples them once a minute and reports them at most once a
minute, at least once an hour. A restart reason of Crash,
Watchdog or Brownout, or a lowest free memory that keeps falling, is worth a
look at the debug log (Brownout usually means the 5 V supply sags).

### DaiBee cluster 0xFC00

Manufacturer-specific, manufacturer code `0x131B`, endpoint 1. Defined in
`main/zigbee/DaiBeeCluster.h`; `custom_components/daibee/quirk.py` must use the same ids and values.

| Id | Name | Type | Access | Values |
|---|---|---|---|---|
| 0x0000 | fan_speed | enum8 | R/W, report | 0 auto, 1 quiet, 2..6 speed 1..5 |
| 0x0001 | swing | enum8 | R/W, report | 0 off, 1 vertical, 2 horizontal, 3 both |
| 0x0002 | powerful | bool | R/W, report | |
| 0x0003 | econo | bool | R/W, report | |
| 0x0004 | ac_mode | enum8 | R/W, report | 0 off, 1 auto, 2 cool, 3 heat, 4 dry, 5 fan only |
| 0x0010 | compressor_frequency | uint16 | R, report | Hz |
| 0x0011 | coil_temperature | int16 | R, report | 0.01 °C, 0x8000 unknown |
| 0x0012 | outdoor_temperature | int16 | R, report | 0.01 °C, 0x8000 unknown |
| 0x0013 | aircon_connected | bool | R, report | |
| 0x0020 | free_heap | uint32 | R, report | bytes |
| 0x0021 | min_free_heap | uint32 | R, report | bytes, since the last restart |
| 0x0022 | cpu_load | uint8 | R, report | %, 0xFF unknown (firmware built without FreeRTOS run-time stats) |
| 0x0023 | uptime | uint32 | R, report | seconds |
| 0x0024 | reset_reason | enum8 | R, report | 0 unknown, 1 power on, 2 external, 3 software, 4 crash, 5 watchdog, 6 brownout, 7 other |
| 0x0030 | run_hours | uint32 | R/W, report | hours the unit was on; write to set (0 = reset), kept in NVS |
| 0x0031 | compressor_hours | uint32 | R/W, report | hours the compressor ran; write to set, kept in NVS |
| 0x0040 | dry_out_enabled | bool | R/W, report | dry-out after cooling on/off, kept in NVS |
| 0x0041 | dry_out_minutes | uint16 | R/W, report | dry-out time 10 .. 180 min (others: INVALID_VALUE), kept in NVS |
| 0x0042 | dry_out_active | bool | R, report | a dry-out is running |
| 0x0043 | smart_dry_out | bool | R/W, report | end the dry-out when the coil is dry, kept in NVS |
| 0x0044 | self_clean | bool | R/W, report | write 1 to start, 0 to stop; reads 1 while the program runs |
| 0x0045 | self_clean_status | enum8 | R, report | 0 idle, 1 cooling, 2 drying |

## OTA updates via ZHA

**With the integration** nothing has to be configured. Each DaiBee release in
HACS contains the matching firmware, and the integration adds its firmware
folder (`custom_components/daibee/firmware`) to ZHA's update sources while Home
Assistant runs, for DaiBee devices only (manufacturer code `0x131B`). It does
that again whenever ZHA is reloaded. After updating DaiBee in HACS and
restarting Home Assistant, the new firmware is offered: DaiBee asks for updates
5 minutes after boot and then daily, and the update shows up on the device
page in ZHA. Click install.

ZHA itself only takes extra update sources from `configuration.yaml`, read at
start. zigpy has no public way to add one at runtime, so the integration adds
it to zigpy's provider list directly. If a future zigpy version changes that,
the integration shows the repair **DaiBee firmware updates not offered in ZHA**
and the YAML method below still works. Firmware updates also stay off if you
switched OTA off in ZHA's `zigpy_config`.

**Without the integration** (or as the workaround): once, in
`configuration.yaml` on the Home Assistant that the unit is paired to, then
restart Home Assistant:

```yaml
zha:
  zigpy_config:
    ota:
      extra_providers:
        - type: advanced
          path: /config/zigbee_ota
          warning: I understand I can *destroy* my devices by enabling OTA updates from files. Some OTA updates can be mistakenly applied to the wrong device, breaking it. I am consciously using this at my own risk.
```

With the integration, switch on **Also copy the firmware to a folder** in its
options to fill `/config/zigbee_ota` with each release (older DaiBee files are
removed). Without it, copy the `.zigbee` file from the release there yourself.

**Manually** (own builds):

1. `idf.py menuconfig` -> DaiBee -> Zigbee -> raise **OTA file version**.
2. `idf.py build && tools/make_ota.sh`
3. Copy `build/ota/*.zigbee` to `/config/custom_components/daibee/firmware`
   (with the integration; the next DaiBee update in HACS replaces it) or to your
   YAML OTA folder, and reload ZHA.
4. Install the update from the device page.

Release builds use OTA file version `0x00MMmmpp` for version MM.mm.pp. A manual
build only gets offered if its OTA file version is higher than the installed one.

If a new image cannot boot and join the network, the bootloader rolls back to
the previous one on the next reset.

**Test one OTA round at home before the trip.**

## Releases

Publishing a GitHub release with a tag `vX.Y.Z` runs `.github/workflows/release.yml`.
It builds the firmware with the S21 backend (ESP-IDF v5.5.6) and attaches:

| File | For |
|---|---|
| `daibee.zip` | HACS: the integration with `firmware/daibee-X.Y.Z.zigbee` |
| `daibee-X.Y.Z.zigbee` | OTA file for ZHA (manual installs) |
| `daibee-X.Y.Z-full.bin` | first flash of a new board: `esptool.py --chip esp32h2 write_flash 0x0 daibee-X.Y.Z-full.bin` |

HACS offers the latest releases as updates. Pull requests build the same files
as a workflow artifact (version 0.0.0) to check that everything compiles.

## Switching to the real aircon

Release builds already use the S21 backend. For own builds:
`idf.py menuconfig` -> DaiBee -> Aircon backend -> **Daikin S21 over UART**.

Defaults: UART1, RX = GPIO10 (from S21 pin 2), TX = GPIO11 (to S21 pin 3),
no inversion (the level shifter does not invert).

### Level shifter

The BerryBase LLC-35 has two kinds of channels:

- **TX channel** (TXI on the LV side, TXO on the HV side): a MOSFET, so it can
  raise 3.3 V to 5 V. **The ESP32's TX (GPIO11) must use a TX channel.**
- **RX channel** (RXI on the HV side, RXO on the LV side): only a resistor
  divider, 5 V -> 3.3 V. Fine for signals going *to* the ESP32, useless in the
  other direction.

Tested wiring: data to the ESP32 through the **RX channel**, data from the
ESP32 through a **TX channel**. Power: HV = 5 V, LV = 3V3 from the board, GND
on both sides.

### Wiring at the aircon

| S21 pin | Connection |
|---|---|
| 1 | not connected |
| 2 (aircon TX) | -> RX channel, HV side (RXI) -> LV side (RXO) -> GPIO10 |
| 3 (aircon RX) | <- TX channel, HV side (TXO) <- LV side (TXI) <- GPIO11 |
| 4 (12-14 V) | -> buck converter IN; buck 5 V OUT -> board 5V0 and shifter HV |
| 5 (GND) | -> buck GND, board GND, shifter GND (both sides) |

Board 3V3 -> shifter LV. Never connect USB while the board runs from the buck
converter. Check the S21 pinout of your unit before connecting.

If DaiBee receives nothing from the unit (log: only timeouts, no `RX` frames),
move S21 pin 2 from the RX channel to the second TX channel (TXO -> TXI ->
GPIO10). The TX channels have pull-up resistors on both sides, so they also
work if the unit's output only pulls the line low (open drain); the RX
channel's divider does not.

Test against a simulator first (USB-TTL adapter on 5 V), see below.

Raw S21 frames are logged at debug level:

```bash
idf.py menuconfig   # Component config -> Log -> Log Level -> Default log verbosity: Debug
```

## S21 simulator

`tools/s21sim.py` pretends to be a Daikin indoor unit. It runs on Windows
directly (no WSL needed) or on Linux, and needs Python 3.8+ and pyserial.

Wiring (see "Level shifter" above): USB-TTL adapter (jumper on 5 V) TXD ->
RX channel HV side (RXI) -> LV side (RXO) -> GPIO10; GPIO11 -> TX channel LV
side (TXI) -> HV side (TXO) -> adapter RXD; adapter 5V -> HV, board 3V3 -> LV,
all GNDs together. The board itself stays powered from its USB port.

Without the shifter, for a quick test: adapter jumper on **3.3 V**, adapter TXD
-> GPIO10, GPIO11 -> adapter RXD, GND -> GND.

```bash
pip install pyserial
python tools/s21sim.py --list        # find the adapter's port (CH340: USB-SERIAL CH340)
python tools/s21sim.py COM6          # or /dev/ttyUSB0
```

It answers `F1 F5 F6 F7 F9 RH Ra RI Rd RG`, applies `D1 D5 D6 D7` and NAKs
everything else. A simple room model moves the temperature towards the setpoint
and reports a compressor frequency while it does. At the `s21>` prompt:

| Command | Effect |
|---|---|
| `status`, `stats` | show the simulated unit / frame counters |
| `power on`, `mode heat`, `set 21.5`, `fan quiet`, `swing both`, `powerful on`, `econo on` | change the unit like the IR remote; ZHA should follow within one poll |
| `room 19.5`, `outdoor -3`, `coil 40`, `hz 60`, `drift off` | sensor values; `drift off` freezes them |
| `disable RH Ra` / `enable RH Ra` | unit without these queries (DaiBee falls back to `F9`) |
| `silent on` / `silent off` | unit stops answering (DaiBee reports offline after 3 polls) |
| `verbose on` | print every frame |

Options: `-v` (verbose), `--no-drift`, `--disable RH,Ra`, `--room 24`,
`--outdoor 5`, `--reply-delay 20` (ms between ACK and reply).

Reply formats follow the Faikout wiki. The simulator checks wiring and firmware
logic; whether a real unit behaves the same is only proven on the unit itself
(or against the Faikout simulator).

## Faikout simulator (cross-check)

Faikout's own S21 simulator (`Tools/Simulators/faikin-s21` in
[ESP32-Faikout](https://codeberg.org/RevK/ESP32-Faikout)) comes from people who
tested against real Daikin units, so it checks DaiBee's reading of the protocol
rather than only the wiring. It is a Linux program; on Windows run it in WSL
with the USB-TTL adapter passed through by `usbipd` (the board stays on
Windows).

```bash
# WSL, once per start: CH340 driver (or put "ch341" in /etc/modules-load.d/ch341.conf)
sudo modprobe ch341
# build
cd ESP32-Faikout/Tools/Simulators && make faikin-s21 s21-control
# faikin-s21 does not set the port speed on Linux: set it before every start
stty -F /dev/ttyUSB0 2400 cs8 parenb -parodd cstopb raw -echo -ixon -ixoff
./faikin-s21 -p /dev/ttyUSB0 -v -V power on mode 3 temp 22.5 fan 3
```

`mode` is put into the reply as given, i.e. the S21 code: 1 auto, 2 dry,
3 cool, 4 heat, 6 fan only (the numbers in its `--help` are a different
enumeration). `fan` 0 = auto, 1-5 = speed, 6 = quiet. It does not know `RG`.

## S21 protocol

Our own codec in `main/ac/S21Protocol.*`, written from the public protocol
documentation of the Faikout project
(https://codeberg.org/RevK/ESP32-Faikout/wiki/S21-Protocol).

Poll cycle (every 3 s): `F1 F5 F6 F7 RH Ra RI Rd RG`, plus `F9` if the unit
does not answer `RH`/`Ra`. Queries a unit NAKs three times in a row are
dropped from the cycle. Writes: `D1` (power/mode/setpoint/fan), `D5` (swing),
`D6` (powerful, other bits kept from the last `G6`), `D7` (econo, demand kept).

A compressor frequency of `999` is treated as "no value" (some units send it
when they do not report the frequency).

```bash
test/run_tests.sh      # host unit tests, needs only g++
test/run_sim_tests.sh  # real S21Aircon/S21Link/Codec code against tools/s21sim.py (Linux/WSL, g++, pyserial)
```

## Mapping to ZHA

| Aircon | ZCL | HA climate |
|---|---|---|
| power off | SystemMode Off | off |
| auto / cool / heat | SystemMode Auto / Cool / Heat | heat_cool / cool / heat |
| dry / fan | SystemMode Dry / FanOnly | dry / fan_only (if ZHA offers them) |
| setpoint | cool: cooling setpoint (heating parked at 18.0); heat: heating setpoint (cooling parked at 30.0); otherwise both | target temperature (auto: low = high) |
| room temp | LocalTemperature | current temperature |
| compressor running | RunningState heat/cool/fan | hvac action |
| fan auto / quiet,1,2 / 3 / 4,5 | FanMode auto / low / medium / high | fan mode |

The Zigbee stack rejects a setpoint write that puts the heating setpoint above
the cooling setpoint, before DaiBee sees it. That is why the setpoint the
current mode does not use is parked at the limit; with both at the same value
HA could only raise the temperature in cool mode (firmware before 0.3.1:
`INVALID_VALUE` when lowering it).

The stack also stores a written value before DaiBee hears about the write, and
it answers SUCCESS whatever DaiBee returns. So DaiBee keeps its own copy of the
setpoints it last published, and after every command the backend publishes the
state the aircon really took over (on the second poll), which puts rounded or
refused values back in HA. Firmware 0.3.1 compared setpoint writes with the
stored attribute and therefore dropped all of them; fixed in 0.3.2.

Writes: low -> speed 1, medium -> speed 3, high -> speed 5.
Exact fan speeds (incl. quiet), swing, powerful and econo: DaiBee cluster, see
"ZHA quirk" above.

## License

Apache License 2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE).
`main/zigbee/OtaFileParser.*` and `tools/image_builder_tool.py` come from
Espressif's esp-zigbee-sdk examples and are CC0-1.0 (public domain).
