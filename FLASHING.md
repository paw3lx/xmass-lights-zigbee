# Flashing guide

Step by step, from an empty computer to lights switched from Home Assistant.

**One-time setup:** steps 1–6. **Every later update:** only step 8 (over the air, no cables).

---

## What you need

- [ ] Seeed XIAO nRF52840 Sense
- [ ] Seeed XIAO Expansion Board (exposes the SWD pins, so no soldering is needed)
- [ ] Raspberry Pi Pico or Pico 2 (used as the programmer)
- [ ] 3 female–female jumper wires
- [ ] 2 USB cables (one for the Pico, one USB-C for the XIAO)
- [ ] A computer with VS Code (Windows, macOS or Linux)
- [ ] Home Assistant with Zigbee2MQTT and a mains-powered Zigbee router near the lights

---

## 1. Install the build tools

1. Install **VS Code** and the **nRF Connect for VS Code** extension pack.
2. In the nRF Connect panel, choose *Create a new application* → *Browse nRF Connect SDK Add-on Index*.
3. Select **Zigbee R23** (v2.0.x).
4. Let the extension install the matching SDK (v3.4.x) and toolchain. This takes a while.

All the commands below are run in the **nRF Connect terminal** in VS Code (*nRF Connect: Create Shell Terminal*), so `west`, `python` and `pip` are on the path.

<details>
<summary>Command line alternative</summary>

```bash
west init -m https://github.com/nrfconnect/ncs-zigbee --mr v2.0.0 zigbee-ws
cd zigbee-ws
west update
```

Install the toolchain with `nrfutil sdk-manager`.
</details>

## 2. Get the project and build it

```bash
cd zigbee-ws
git clone https://github.com/paw3lx/xmass-lights-zigbee.git
west build -b xiao_ble/nrf52840/sense --sysbuild xmass-lights-zigbee -d xmass-lights-zigbee/build
```

In VS Code, *Add build configuration* with board `xiao_ble/nrf52840/sense` and *System build (sysbuild)* produces the same result in the same folder.

The build is OK when `xmass-lights-zigbee/build/` contains:

| File | Used for |
|---|---|
| `mcuboot/zephyr/zephyr.hex` | bootloader, first flash over SWD |
| `xmass-lights-zigbee/zephyr/zephyr.signed.hex` | signed application, first flash over SWD |
| `*.zigbee` | OTA updates over Zigbee |

`west flash` writes both `.hex` files, so you do not need to handle them yourself.

## 3. Turn the Pico into a programmer

1. Download `debugprobe_on_pico.uf2` from [raspberrypi/debugprobe releases](https://github.com/raspberrypi/debugprobe/releases). For a **Pico 2**, download `debugprobe_on_pico2.uf2`.
2. Hold **BOOTSEL** on the Pico and plug it into the computer.
3. Copy the file to the **RPI-RP2** drive. The Pico reboots as an SWD programmer.

## 4. Connect everything

1. Put the XIAO into the Expansion Board.
2. Connect the Pico to the **SWD** header on the Expansion Board:

   | Pico | Expansion Board SWD |
   |---|---|
   | GP2 (pin 4) | SWCLK |
   | GP3 (pin 5) | SWDIO |
   | GND (pin 3 or 38) | GND |

3. Plug the Pico into the computer with USB.
4. Plug the XIAO into the computer with its own USB-C (this powers it).

> Do **not** connect 3V3 between the Pico and the XIAO.
> No batteries connected to the XIAO at this point.

## 5. Flash (one time)

Install pyOCD and check that the programmer is visible:

```bash
pip install pyocd
pyocd list
```

You should see `Debugprobe on Pico (CMSIS-DAP)`. Then erase and flash:

```bash
pyocd erase --chip -t nrf52840
west flash -d xmass-lights-zigbee/build --runner pyocd --dt-flash=n
```

`--dt-flash=n` is required with this SDK version. Without it, `west flash` stops with `KeyError: 'CONFIG_FLASH_LOAD_OFFSET'`. The `.hex` files already contain their addresses.

> ⚠️ The erase removes the factory UF2 bootloader (drag-and-drop flashing over USB). That is expected: MCUboot replaces it. See [Restore the factory bootloader](#restore-the-factory-bootloader) if you ever want it back.

The XIAO restarts and starts looking for a Zigbee network. You can now disconnect the Pico.

## 6. Pair with Zigbee2MQTT

1. Copy `z2m/xmas_lights.mjs` to `external_converters/` in the Zigbee2MQTT data directory (usually `/homeassistant/zigbee2mqtt/`), then restart Zigbee2MQTT.
2. In Zigbee2MQTT, click **Permit join (All)** first, then power up or reset the XIAO. If the device starts before *Permit join* is on, its first attempts fail and it waits longer between retries, so joining can take a few minutes.
3. Press the reset button on the XIAO.
4. Watch the LED on the XIAO:

   | LED | Meaning |
   |---|---|
   | 3 green blinks | joined the network ✅ |
   | 2 red blinks | join failed, retries automatically |
   | 5 red blinks at power-up | factory reset (button on D1 held) |

5. The device shows up in Zigbee2MQTT as **DIY XmasLights** and in Home Assistant as a dimmable light (with an effect list from 1.2.0) plus battery and voltage sensors.

## 7. Move to batteries

1. **Unplug USB first.** Never connect USB while AA batteries are connected: the on-board charger would try to charge them.
2. Wire the XIAO, BC547B and lights as shown in the [README](README.md#wiring).
3. Insert the batteries. After a few seconds the LED blinks green 3×.
4. Toggle the lights from Home Assistant. Expect about 1 s of delay.

---

## 8. Updating the firmware (over the air)

No cables, no programmer. The XIAO can stay inside the decoration.

1. Make your changes and **bump the version** in `prj.conf`:
   ```
   CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION="1.2.0"
   ```
2. Build:
   ```bash
   west build -d xmass-lights-zigbee/build
   ```
3. Copy `xmass-lights-zigbee/build/*.zigbee` to `xmas_lights_ota/` in the Zigbee2MQTT data directory (the folder with `configuration.yaml` and `external_converters/`).
4. **First update only:**
   - copy `z2m/xmas_lights_ota_index.json` to the Zigbee2MQTT data directory,
   - add this to the Zigbee2MQTT configuration:
     ```yaml
     ota:
       zigbee_ota_override_index_location: xmas_lights_ota_index.json
     ```
5. Put the new file name into `xmas_lights_ota_index.json`, then restart Zigbee2MQTT.
6. Open the device → **OTA** tab → *Check for new updates* → **Update**.
7. Wait 10–30 minutes. The device reboots by itself and runs the new version.
8. Zigbee2MQTT shows the version as a raw number: `16777216` = 1.0.0, `16777472` = 1.0.1, `16842752` = 1.1.0, `16843008` = 1.1.1, `16908288` = 1.2.0 (`0xMMmmpp00` in decimal).

If the download is interrupted (for example, the batteries are swapped), it resumes where it stopped.

---

## Troubleshooting

| Problem | What to check |
|---|---|
| `pyocd list` shows nothing | Pico flashed with the correct `.uf2` (Pico vs. Pico 2)? Try another USB cable: some are charge-only. |
| `No ACK` / cannot connect to target | SWDIO and SWCLK swapped? GND connected? XIAO powered over its USB-C? |
| Build error in devicetree | Copy the full error message into an issue. |
| Never blinks green | *Permit join* enabled? Zigbee router in range? |
| `KeyError: 'CONFIG_FLASH_LOAD_OFFSET'` on `west flash` | Add `--dt-flash=n`. |
| Battery shows *unknown* right after joining | Normal for up to an hour: reporting is limited to once per hour. In the Zigbee2MQTT device page, *Exposes* → refresh battery to read it now. |
| OTA not offered | Version in `prj.conf` higher than the installed one? Converter copied? File name in the index correct? |

## Restore the factory bootloader

To go back to the original UF2 bootloader (drag-and-drop over USB, Arduino):

1. Download the bootloader `.hex` for **xiao_nrf52840_ble_sense** from [adafruit/Adafruit_nRF52_Bootloader releases](https://github.com/adafruit/Adafruit_nRF52_Bootloader/releases).
2. Connect the Pico as in step 4, then:
   ```bash
   pyocd erase --chip -t nrf52840
   pyocd flash -t nrf52840 xiao_nrf52840_ble_sense_bootloader-*.hex
   ```
