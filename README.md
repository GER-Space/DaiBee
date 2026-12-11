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
| S21 link layer (UART 2400 8E2, framing, ACK) | done, needs check against Faikout |
| S21 protocol codec (poll set, decode, encode) | **TODO: port from Faikout** (`main/ac/S21Aircon.cpp`) |
| DaiBee cluster 0xFC00 + ZHA quirk (fan speeds, swing, powerful, econo) | later, via OTA |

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
  zigbee/OtaClient.*     Zigbee OTA client
  util/ResetButton.*     long press -> factory reset
tools/make_ota.sh        build the .zigbee OTA file for ZHA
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

Before connecting an aircon, fill in `S21Codec` in `main/ac/S21Aircon.cpp`
from Faikout and check the marked `TODO(port)` items in `main/ac/S21Link.cpp`.
Test against the Faikout simulator first (USB-TTL adapter on 5 V).

Raw S21 frames are logged at debug level:

```bash
idf.py menuconfig   # Component config -> Log -> Default log verbosity: Debug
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
Exact speeds, swing, powerful and econo come with the DaiBee cluster later.
