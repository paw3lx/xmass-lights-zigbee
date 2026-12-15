# xmass-lights-zigbee

Battery powered Christmas lights (2×AA) controlled from Home Assistant over Zigbee, with over-the-air (OTA) firmware updates.

- **Board:** Seeed XIAO nRF52840 Sense
- **Firmware:** nRF Connect SDK + Zigbee R23 add-on, Sleepy End Device, on/off, dimming and light effects, battery reporting, Zigbee OTA via MCUboot
- **Home Assistant:** Zigbee2MQTT

**➡️ Step-by-step flashing guide: [FLASHING.md](FLASHING.md)**

> **Status:** built and tested on hardware: flashing over SWD, joining Zigbee2MQTT, on/off control, battery reporting and an OTA update (1.0.0 → 1.0.1) all work. The project is based on the official Nordic samples (Light switch and Light bulb from the Zigbee R23 add-on v2.0) and the Zephyr XIAO BLE board definition.

---

## How it works

- The XIAO and the lights are both powered directly from the 2×AA batteries.
- The XIAO switches the negative lead of the lights through a BC547B transistor.
- The device sleeps most of the time. Every second it wakes up and polls its parent router for pending commands, so the reaction delay is about 1 s.
- Light effects (from 1.2.0) run on the device itself. Home Assistant only sends which effect to use, so they need no extra radio traffic. See [Light effects](#light-effects).
- New firmware is downloaded over Zigbee into the external 2 MB QSPI flash. On reboot, MCUboot verifies the image and installs it.

## Hardware

### Parts

- Seeed XIAO nRF52840 Sense
- BC547B NPN transistor (good up to ~50–60 mA of LED current; for more, use a BC337 or an AO3400 MOSFET)
- 1 kΩ resistor (base)
- 47 kΩ resistor (base pull-down)
- Optional: push button for Zigbee factory reset
- Optional: 100 µF capacitor between BAT+ and BAT− if the battery wires are long

### Wiring

```
2×AA (+) ──┬──────────────────────── Lights (+)
           │
        BAT+ (XIAO)                  Lights (−)
                                         │
        D3 / P0.29 ──[1 kΩ]──┬──── B   BC547B (C = top, E = bottom)
                             │           │
                          [47 kΩ]        │
                             │           │
2×AA (−) ── BAT− (XIAO) ─────┴───────── E (GND)

Optional: D1 / P0.03 ──[button]── GND   (hold at power-up = factory reset)
```

- **BC547B pinout:** with the flat side facing you, the legs are C, B, E from left to right.
- **Measure the LED current first:** if it is above ~50 mA, use a BC337 or a MOSFET instead of the BC547B.
- **Connect after the battery box switch,** so the switch turns off the whole device.

> ⚠️ **Never connect USB while the AA batteries are connected.** The XIAO has a Li-Po charger that will try to charge the alkaline cells.

### Power consumption

| State | Current |
|---|---|
| Sleeping, 1 s poll interval | ~15–25 µA |
| Lights on | depends on the LEDs, typically 20–50 mA |

On standby alone, a pair of AA cells lasts years. In practice, battery life is determined by how long the lights are on.

### Light effects

Pick an effect in the Home Assistant light dialog (*Effect*), or in automations with `light.turn_on` and `effect: "🕯️ Candle"` (the name exactly as shown in the list, emoji included). The whole string changes together, at a fixed speed. The brightness setting is the peak of the effect. After a battery change the device starts with *Solid*.

| Effect | What you see | LED energy vs. Solid* |
|---|---|---|
| 💡 Solid | Steady light (default) | 100 % |
| 🌊 Breathe | Smooth fade between 10 % and 100 % brightness, 5 s per cycle | ~40 % |
| 🕯️ Candle | Restless flicker with occasional deeper dips, like a flame | ~75 % |
| ✨ Twinkle | Steady at ~85 % brightness, with a short flash or dip every 1.5–4.5 s | ~75 % |
| 🌅 Slow glow | Very slow drift between ~55 % and 100 % brightness, 30 s per cycle | ~60 % |
| ⚡ Blink | 1 s on, 1 s off | 50 % |

\* At the same brightness setting, estimated from the gamma curve.

While an effect runs, the chip wakes up every 20 ms to set the next brightness (Blink: once per second). That adds roughly 5–20 µA, which is small next to the LED current. With the lights off, the effect stops and the standby current is unchanged.

The effect is a custom cluster (`0xFC00`, attribute `0x0000`, enum) defined in the firmware and in the Zigbee2MQTT converter. Effects need `CONFIG_XMAS_DIMMING=y`.

### Battery monitoring

The battery level is shown in Home Assistant as two sensors: **battery** (%) and **voltage** (V).

- **No extra wiring.** The nRF52840 measures its own supply voltage (VDD) with the internal ADC. With 2×AA the XIAO's LDO is in dropout, so VDD follows the battery voltage closely.
- **Once per hour, only while the lights are off.** The LED load pulls the voltage down, so a measurement with the lights on would read low. If the lights are on, the measurement is retried every 10 minutes.
- **Percentage** comes from a 2×AA alkaline discharge curve: 3.0 V = 100 %, 2.0 V = 0 %. Alkaline cells sit around 2.6–2.8 V for most of their life and then drop quickly, so the percentage is approximate. The low-battery warning is reliable.
- **NiMH rechargeables** (2.4–2.6 V for most of their life) would show misleading percentages. Adjust `battery_curve` in `src/main.c` if you use them.
- **First measurement** runs 5 seconds after startup and again after every (re)join.
- **Reporting:** the converter limits reports to once per hour (and at least every 4 hours), so the first value can take up to an hour to show up. To read it immediately, refresh the battery value on the device page in Zigbee2MQTT.

> After updating a device that was paired with an older firmware, click **Reconfigure** on the device in Zigbee2MQTT, so it sets up reporting for the new battery attributes.

## Memory layout

The factory UF2 bootloader is replaced with MCUboot:

| Address | Partition | Size |
|---|---|---|
| 0x00000 | MCUboot | 64 KB |
| 0x10000 | Application (slot 0) | 916 KB |
| 0xF5000 | Storage | 8 KB |
| 0xF7000 | ZBOSS NVRAM (network data) | 32 KB |
| 0xFF000 | ZBOSS product config | 4 KB |
| QSPI 0x0 | Update image (slot 1) | 916 KB |

## Project structure

```
├── CMakeLists.txt, Kconfig, Kconfig.sysbuild
├── prj.conf                                   # Zigbee, low power, OTA
├── sysbuild.conf                              # enables MCUboot
├── boards/xiao_ble_nrf52840_sense.overlay     # pins, memory layout, IMU off
├── sysbuild/mcuboot/                          # MCUboot config for the XIAO
├── include/zb_mem_config_custom.h
├── src/main.c                                 # device logic
└── z2m/                                       # Zigbee2MQTT converter and OTA index
```

---

## 1. Install nRF Connect SDK with the Zigbee add-on

Zigbee is no longer part of nRF Connect SDK itself. It ships as a separate add-on (**Zigbee R23**), which supports the nRF52840 including FOTA.

**Option A, VS Code:**

1. Install **nRF Connect for VS Code**.
2. In the nRF Connect panel, choose *Create a new application* → *Browse nRF Connect SDK Add-on Index*.
3. Select **Zigbee R23**, latest version (v2.0.x).
4. The extension installs the matching SDK (v3.4.x) and toolchain.

**Option B, command line:**

```bash
west init -m https://github.com/nrfconnect/ncs-zigbee --mr v2.0.0 zigbee-ws
cd zigbee-ws
west update
```

Install the toolchain with `nrfutil sdk-manager` or from VS Code.

## 2. Build

Clone this repository into the workspace, next to `ncs-zigbee`:

```bash
cd zigbee-ws
git clone https://github.com/paw3lx/xmass-lights-zigbee.git
west build -b xiao_ble/nrf52840/sense --sysbuild xmass-lights-zigbee -d xmass-lights-zigbee/build
```

In VS Code: *Add build configuration*, board `xiao_ble/nrf52840/sense`, with *System build (sysbuild)* enabled. Leave *Extra CMake arguments* empty. VS Code builds into the same `xmass-lights-zigbee/build/` folder.

Build outputs in `xmass-lights-zigbee/build/`:

- `mcuboot/zephyr/zephyr.hex` and `xmass-lights-zigbee/zephyr/zephyr.signed.hex`: MCUboot and the signed application. `west flash` writes both **once** over SWD. This SDK version does not create a `merged.hex`.
- `*.zigbee`: the OTA update file, e.g. `127F-0141-01000100-xmas-lights.zigbee`.

## 3. Make a programmer from a Raspberry Pi Pico (one time)

1. Download `debugprobe_on_pico.uf2` from [raspberrypi/debugprobe releases](https://github.com/raspberrypi/debugprobe/releases). For a Pico 2, download `debugprobe_on_pico2.uf2`.
2. Hold **BOOTSEL** on the Pico and plug it into the computer.
3. Copy the `.uf2` file to the **RPI-RP2** drive. The Pico reboots as a CMSIS-DAP SWD probe.

### Connect the Pico to the XIAO

The easiest way is the **Seeed XIAO Expansion Board**, which exposes the XIAO's SWD pads on a 2.54 mm header, so no soldering is needed. Without the expansion board, solder wires to the SWDIO, SWCLK and GND pads on the bottom of the XIAO.

| Pico (pin) | XIAO SWD |
|---|---|
| GP2 (pin 4) | SWCLK |
| GP3 (pin 5) | SWDIO |
| GND (pin 3 or 38) | GND |

- Do **not** connect 3V3. Power the XIAO from its own USB-C and the Pico from its own USB.
- Batteries must be disconnected.

### Install pyOCD

```bash
pip install pyocd
pyocd list    # should show "Debugprobe on Pico (CMSIS-DAP)"
```

## 4. First flash (one time)

> ⚠️ This permanently removes the factory UF2 bootloader. After this, the XIAO can only be updated over Zigbee OTA or SWD. The UF2 bootloader can be restored over SWD if ever needed.

```bash
# Full chip erase (including UICR and the old bootloader)
pyocd erase --chip -t nrf52840

# Flash MCUboot + application
west flash -d xmass-lights-zigbee/build --runner pyocd --dt-flash=n
```

`--dt-flash=n` is required with this SDK version (otherwise: `KeyError: 'CONFIG_FLASH_LOAD_OFFSET'`).

With a J-Link, use `west flash -d xmass-lights-zigbee/build --erase` instead.

## 5. Pair with Zigbee2MQTT (on USB, no batteries)

1. In Zigbee2MQTT, click **Permit join (All)**.
2. Then reset the XIAO. If it starts before *Permit join* is on, it backs off between attempts and joining can take a few minutes.
3. The device scans all channels and joins the network:
   - **3 green blinks:** joined,
   - **2 red blinks:** failed. It retries automatically, and a reset forces a new attempt.
4. The device appears as `DIY XmasLights`.

## 6. Zigbee2MQTT external converter

Copy `z2m/xmas_lights.mjs` to the `external_converters/` folder in the Zigbee2MQTT data directory, and restart Zigbee2MQTT. With the Home Assistant app (add-on), the data directory is usually `/homeassistant/zigbee2mqtt/` (`/config/zigbee2mqtt/` on older installs). Create the folder if it does not exist.

The converter gives the device a fixed model name, a dimmable light with an effect list, battery sensors and the **OTA** tab. Without it, Zigbee2MQTT still generates a switch, but without OTA. Update the converter in Zigbee2MQTT whenever it changes in this repository (for 1.2.0: the effects), and restart Zigbee2MQTT.

## 7. Run on batteries

1. Disconnect USB.
2. Wire the board as shown in [Wiring](#wiring).
3. Insert the batteries. The device remembers the network and blinks green 3× after a few seconds.
4. Toggle the lights from Home Assistant. Expect about 1 s of delay.

## 8. OTA update

1. Change the code and **bump the version** in `prj.conf`:
   ```
   CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="1.2.0"
   ```
   Zigbee2MQTT only offers images with a higher version.
2. Build as in step 2.
3. Copy the new `*.zigbee` file to `xmas_lights_ota/` in the Zigbee2MQTT data directory (the folder with `configuration.yaml` and `external_converters/`). Tip: keep a copy of the layout in a local `ota/` folder (ignored by git) and copy its contents over.
4. Copy `z2m/xmas_lights_ota_index.json` to the Zigbee2MQTT data directory and set the file name in it.
5. In the Zigbee2MQTT configuration (`configuration.yaml` or *Settings → OTA*), add:
   ```yaml
   ota:
     zigbee_ota_override_index_location: xmas_lights_ota_index.json
   ```
6. Restart Zigbee2MQTT, open the device → **OTA** tab → *Check for new updates* → **Update**.
7. The transfer usually takes 10–30 minutes. The device then reboots and MCUboot installs the new image. An interrupted download resumes where it stopped.
8. Zigbee2MQTT shows the installed version as a raw number: `16777216` = 1.0.0, `16777472` = 1.0.1, `16842752` = 1.1.0, `16843008` = 1.1.1, `16908288` = 1.2.0.

The device also checks for new images on its own every 60 minutes.

## 9. Zigbee factory reset

Hold the button on **D1** (to GND) while inserting the batteries or resetting the board. The red LED blinks 5×, the network data is erased, and the device starts searching for a network. Enable *Permit join* in Zigbee2MQTT first.

## Configuration

| Setting | Where | Default |
|---|---|---|
| Parent poll interval (delay vs. power) | `prj.conf`: `CONFIG_XMAS_POLL_INTERVAL_MS` | 1000 ms |
| Battery measurement interval | `prj.conf`: `CONFIG_XMAS_BATTERY_MEASURE_INTERVAL_MIN` | 60 min |
| Battery discharge curve | `src/main.c`: `battery_curve` | 2×AA alkaline |
| Lights pin | `boards/...overlay`: `lights_out` | D3 / P0.29 |
| Reset button pin | `boards/...overlay`: `reset_btn` | D1 / P0.03 |
| Model name in Zigbee2MQTT | `src/main.c`: `XMAS_MODEL_ID` (also in the converter) | XmasLights |
| Firmware version | `prj.conf`: `CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION` | 1.2.0 |
| Effect speeds and shapes | `src/main.c`: `BREATHE_*`, `TWINKLE_*` and so on | see [Light effects](#light-effects) |

## Troubleshooting

- **Does not join:** make sure *Permit join* is enabled and that a mains-powered Zigbee router is in range. A sleepy end device needs a parent nearby.
- **High standby current:** measure it in the battery lead. Expect ~15–25 µA. Hundreds of µA usually means the IMU is still powered, or the device is out of the network and keeps scanning.
- **`west flash` fails with `KeyError: 'CONFIG_FLASH_LOAD_OFFSET'`:** add `--dt-flash=n`.
- **Unused RAM is not powered down on purpose.** The RAM power switches survive soft resets, so MCUboot would crash on reboot with part of its RAM off. Keeping it on costs about 1.6 µA.
- **OTA does not start:** check that the new image has a higher version, that the converter has `ota: true`, and that the path in the index file is relative to the Zigbee2MQTT data directory.

## Ideas

- **Auto-off timer, low-battery protection, soft on/off:** possible without hardware changes.

## License

`src/zboss_mem_globals.c`, `Kconfig.sysbuild` and `sysbuild/mcuboot/prj.conf` are taken from Nordic Semiconductor samples and keep their original license headers (LicenseRef-Nordic-5-Clause).
