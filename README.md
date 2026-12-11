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
| Thermostat (0x0201): power/mode, setpoint, room/outdoor temp, running state | done |
| Fan Control (0x0202): low / medium / high / auto | done |
| Zigbee OTA client (ZHA local folder), automatic rollback of bad images | done |
| BOOT button held 5 s: leave network and re-pair | done |
| Fake aircon backend for development | done |
| S21 link layer (UART 2400 8E2, framing, checksum escape, ACK/NAK) | done |
| S21 codec: power/mode/setpoint/fan, swing, powerful, econo, room/outdoor/coil temp, compressor | done, unit tested; not yet tried on a real unit |
| DaiBee cluster 0xFC00 + ZHA quirk (fan speeds, swing, powerful, econo, sensors) | done, quirk tested against zha 0.0.80, 1.4.1 and 2.5.2; not yet tried in a real HA |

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
  zigbee/ZbDevice.*      stack start, commissioning, signal and ZCL callbacks
  zigbee/ThermostatEp.*  endpoint 1, mapping AcState <-> ZCL attributes
  zigbee/DaiBeeCluster.* DaiBee cluster 0xFC00: attribute ids and mapping
  zigbee/OtaClient.*     Zigbee OTA client
  util/ResetButton.*     long press -> factory reset
zha/daibee.py            ZHA quirk: entities for the DaiBee cluster
tools/make_ota.sh        build the .zigbee OTA file for ZHA
tools/s21sim.py          S21 indoor unit simulator (Python + pyserial, Windows or Linux)
test/run_tests.sh        host unit tests: S21 codec, DaiBee cluster mapping (g++ only)
test/run_quirk_tests.sh  tests for zha/daibee.py (pip install zha zha-quirks pytest pytest-asyncio)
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

## ZHA quirk (extra controls)

The climate entity works without a quirk. For everything the standard clusters
cannot express, install the quirk once per Home Assistant:

1. `configuration.yaml`:
   ```yaml
   zha:
     custom_quirks_path: /config/custom_zha_quirks/
   ```
2. Copy `zha/daibee.py` to `/config/custom_zha_quirks/daibee.py`.
3. Restart Home Assistant. If the entities below do not appear, remove the
   DaiBee device in ZHA and pair it again.

Entities on the DaiBee device page:

| Entity | Type | Values |
|---|---|---|
| Fan speed | select | Auto, Quiet, Speed 1 .. Speed 5 |
| Swing | select | Off, Vertical, Horizontal, Both |
| Powerful | switch | |
| Econo | switch | |
| Outdoor temperature | sensor | °C |
| Coil temperature | sensor (diagnostic) | °C |
| Compressor frequency | sensor (diagnostic) | Hz |
| Aircon connected | binary sensor (diagnostic) | S21 link answers |

ZHA sets up reporting for these attributes when the device is paired with the
quirk installed. Changes are reported at once; after pairing it can take up to
5 minutes until every value has been reported for the first time.

The quirk works with both quirk layouts (`zhaquirks.builder` in current Home
Assistant, `zigpy.quirks.v2` in older versions).

### DaiBee cluster 0xFC00

Manufacturer-specific, manufacturer code `0x131B`, endpoint 1. Defined in
`main/zigbee/DaiBeeCluster.h`; `zha/daibee.py` must use the same ids and values.

| Id | Name | Type | Access | Values |
|---|---|---|---|---|
| 0x0000 | fan_speed | enum8 | R/W, report | 0 auto, 1 quiet, 2..6 speed 1..5 |
| 0x0001 | swing | enum8 | R/W, report | 0 off, 1 vertical, 2 horizontal, 3 both |
| 0x0002 | powerful | bool | R/W, report | |
| 0x0003 | econo | bool | R/W, report | |
| 0x0010 | compressor_frequency | uint16 | R, report | Hz |
| 0x0011 | coil_temperature | int16 | R, report | 0.01 °C, 0x8000 unknown |
| 0x0012 | outdoor_temperature | int16 | R, report | 0.01 °C, 0x8000 unknown |
| 0x0013 | aircon_connected | bool | R, report | |

## OTA updates via ZHA

Once, in `configuration.yaml` on the Home Assistant that the unit is paired to:

```yaml
zha:
  zigpy_config:
    ota:
      extra_providers:
        - type: advanced
          path: /config/zigbee_ota
          warning: I understand I can *destroy* my devices by enabling OTA updates from files. Some OTA updates can be mistakenly applied to the wrong device, breaking it. I am consciously using this at my own risk.
```

For each update:

1. `idf.py menuconfig` -> DaiBee -> Zigbee -> raise **OTA file version**.
2. `idf.py build && tools/make_ota.sh`
3. Copy `build/ota/*.zigbee` to `/config/zigbee_ota` and restart HA.
4. DaiBee asks for updates 5 minutes after boot and then daily; the update shows
   up on the device page in HA. Click install.

If a new image cannot boot and join the network, the bootloader rolls back to
the previous one on the next reset.

**Test one OTA round at home before the trip.**

## Switching to the real aircon

`idf.py menuconfig` -> DaiBee -> Aircon backend -> **Daikin S21 over UART**.

Defaults: UART1, RX = GPIO10 (from S21 pin 2), TX = GPIO11 (to S21 pin 3),
no inversion (the BerryBase BSS138 shifter does not invert).

Test against a simulator first (USB-TTL adapter on 5 V), see below.

Raw S21 frames are logged at debug level:

```bash
idf.py menuconfig   # Component config -> Log -> Log Level -> Default log verbosity: Debug
```

## S21 simulator

`tools/s21sim.py` pretends to be a Daikin indoor unit. It runs on Windows
directly (no WSL needed) or on Linux, and needs Python 3.8+ and pyserial.

Wiring: USB-TTL adapter (jumper on 5 V) TXD -> shifter HV1 -> LV1 -> GPIO10,
GPIO11 -> LV2 -> HV2 -> adapter RXD, adapter 5V -> HV, board 3V3 -> LV, all
GNDs together. The board itself stays powered from its USB port.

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
| setpoint | Occupied heating and cooling setpoint (same value) | target temperature |
| room temp | LocalTemperature | current temperature |
| compressor running | RunningState heat/cool/fan | hvac action |
| fan auto / quiet,1,2 / 3 / 4,5 | FanMode auto / low / medium / high | fan mode |

Writes: low -> speed 1, medium -> speed 3, high -> speed 5.
Exact fan speeds (incl. quiet), swing, powerful and econo: DaiBee cluster, see
"ZHA quirk" above.
