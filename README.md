# ChiplessLRS-Dongle

**A USB joystick for FPV simulators that receives ExpressLRS with nothing but an ESP32-S3.**

<img src="docs/overview.svg" alt="A RadioMaster Zorro sends stick movements by radio to an ESP32-S3 board, which passes them over USB to an FPV simulator on a computer" width="100%" />

**[Open the web flasher](https://thebravewarrior.github.io/ChiplessLRS-Dongle/)**: it installs everything from your browser, in Chrome or Edge on a computer.
You need [a suitable board](#what-you-need), a USB cable and your binding phrase.

> [!IMPORTANT]
> **Set your transmitter to a packet rate of 250 Hz.** It is the only rate that works. At any other, such as 50, 150,
> 500, F500 or D250, the dongle finds no signal and the sticks do not move.

There is no ExpressLRS receiver and no LoRa chip. The ESP32-S3 records raw samples with its own
2.4 GHz Wi-Fi radio, decodes the ExpressLRS packets in software and appears on the computer as a
game controller.

It combines two projects:

- **[ChiplessLRS](https://github.com/HoarderSam/ChiplessLRS)** by HoarderSam (Hoarder Aerospace), which
  made ExpressLRS reception with the ESP32's own radio work. This repository is a modified version of it,
  and most of the code is theirs.
- **[ELRS-Dongle](https://github.com/peburke/ELRS-Dongle)** by Peter Burke, a USB joystick with an ESP32-S3 and
  a normal ExpressLRS receiver. The axis layout and the signal loss behavior come from a modified version of it.

> [!WARNING]
> **For simulators only.** Do not use this to control a real aircraft, or anything else that can hurt someone.

> [!WARNING]
> **Telemetry makes the board transmit, and that has not been measured.** It uses undocumented functions of the
> chip. Neither the transmit power nor unwanted emissions were checked, and nothing here is certified. Telemetry
> is therefore off until you switch it on. You are responsible for following the radio rules where you live.

## What you need

<img src="docs/esp32-s3-n16r8.jpg" alt="Black ESP32-S3 development board with an ESP32-S3-WROOM-1 N16R8 module, an RGB LED and two USB-C ports" width="300" />

*The board used for all tests: an ESP32-S3-WROOM-1 N16R8 module. The white square at the lower left is the RGB LED.*

- An ESP32-S3 board with **8 MB of octal PSRAM** and native USB, such as an ESP32-S3-N16R8 board or a Seeed Studio
  XIAO ESP32-S3. The firmware does not start on boards without PSRAM or with quad PSRAM (the "R2" modules).
- A 2.4 GHz transmitter with ExpressLRS 3.x, set to:

| Setting | Value |
| --- | --- |
| **Packet rate** | **250 Hz, nothing else.** The F and D rates do not work either, not even D250 |
| Switch mode | Hybrid is tested. Wide is supported but was not tested with this version |
| Telemetry ratio | 1:64 is tested |

You can change these in the ExpressLRS Lua script on the transmitter. If you use another packet rate for your aircraft,
remember to set it back before you fly.

## Flash it

### In the browser (recommended)

<a href="https://thebravewarrior.github.io/ChiplessLRS-Dongle/"><img src="docs/web-flasher.jpg" alt="The web flasher: a field for the binding phrase in front of an FPV simulator with a sunset and race gates" width="100%" /></a>

The **[web flasher](https://thebravewarrior.github.io/ChiplessLRS-Dongle/)** writes the firmware and your binding phrase in one go. There is
nothing to install and no serial terminal to open.

1. Open **[thebravewarrior.github.io/ChiplessLRS-Dongle](https://thebravewarrior.github.io/ChiplessLRS-Dongle/)** in Chrome or Edge on a computer.
2. Choose **New installation** and enter the binding phrase of your transmitter. Leave telemetry off, unless you have read
   the warning above and want it.
3. Hold BOOT while you plug the board in at its native USB port (often labeled "USB", not "UART" or "COM").
4. Click **Connect and flash** and choose the port "USB JTAG/serial debug unit".
5. When it is done, unplug the board, plug it in again and switch on the transmitter, set to **250 Hz**.
6. Click **Fly it now**: the page shows your sticks and lets you fly through gates with them.
7. Calibrate the controller in your simulator.

**To update later,** plug the running dongle in without BOOT and choose **Update**. It keeps the binding phrase and the
telemetry setting. The dongle restarts for flashing and gets another port, so the page asks you to choose a second time.

**Your binding phrase stays in your browser.** The page calculates the binding from it and writes only that to the board.

| Problem | What to try |
| --- | --- |
| The page says that the browser cannot reach USB serial ports | Use Chrome or Edge on a computer. Safari does not support this |
| The board is not in the list | Try another USB cable, as some only charge, and the other USB port of the board |
| It cannot connect, or the port is in use | Close serial monitors and other programs that use the board. Then unplug it and hold BOOT while you plug it in again |
| The page warns about PSRAM | The board is probably not suitable, see [What you need](#what-you-need) |
| Flashing worked, but the sticks do not move | First check that the packet rate is **250 Hz**. Then compare the [status LED](#status-led), the binding phrase and the [transmitter settings](#what-you-need) |

### With esptool

The same by hand, for other browsers or systems.

1. Install esptool: `pip install esptool`
2. Hold BOOT while you plug the board in at its native USB port (often labeled "USB", not "UART" or "COM").
3. Write the full image, with your port instead of COM4. This also erases a stored binding phrase:

   ```
   python -m esptool --chip esp32s3 --port COM4 write-flash 0x0 release/ChiplessLRS-Dongle-full.bin
   ```

4. Unplug the board and plug it in again. It now has another port number.
5. Open a serial terminal on that port, with newline line endings, and enter the binding phrase of your transmitter:

   ```
   ELRSPHRASE your binding phrase
   ```

   The board answers `OK`. About 10 seconds after the last command it starts to receive.
6. Calibrate the controller in your simulator.

To update later and keep the binding, send `BOOTLOADER` over the serial port and write only the app:

```
python -m esptool --chip esp32s3 --port COM4 write-flash 0x10000 release/ChiplessLRS-Dongle-app.bin
```

`release/SHA256SUMS` has the checksums of both files.

## Axes

| Channel (EdgeTX order) | Axis |
| --- | --- |
| 1 roll | X |
| 2 pitch | Y |
| 3 throttle | Z |
| 4 yaw | Rx |
| 5 AUX1, usually arm | Ry |
| 6 AUX2 | Rz |
| 7 AUX3 | Slider |
| 8 AUX4 | Dial |

There are eight buttons, because some games ignore controllers without any. They are never pressed.

One second after the last packet, throttle goes low and everything else goes to the middle, the arm switch too.

## Status LED

On boards with an RGB LED (WS2812) on GPIO 48, it uses the colors of an ExpressLRS receiver:

| LED | Meaning |
| --- | --- |
| Rainbow | Starting, or not connected to a computer |
| Two short orange flashes, pause | No binding phrase stored |
| Orange, half a second on and off | Searching, no signal. If it stays like this, check that the packet rate is 250 Hz |
| Dim blue | Signal found, not confirmed yet |
| Blue | Connected at 250 Hz |
| Off | Paused by a serial command, for about 10 seconds |

Some boards have it on GPIO 38. Set `ELRS_RGB_LED_GPIO` with `idf.py menuconfig` and build the firmware yourself.
The single-color LED of the XIAO (GPIO 21) lights up while there is a signal.

## Serial commands

| Command | What it does |
| --- | --- |
| `ELRSPHRASE <phrase>` | Store the binding phrase |
| `ELRSUID?` | Is a binding stored? |
| `ELRSUID CLEAR` | Forget the binding |
| `ELRSTLM ON`, `ELRSTLM OFF`, `ELRSTLM?` | Telemetry: link quality and signal strength for the transmitter. **Off by default, see the warning above** |
| `BOOTLOADER` | Restart, ready for flashing |

Without telemetry the transmitter never shows a connection. The joystick works anyway.

## What was measured

With one ESP32-S3-N16R8, one transmitter (ExpressLRS 3.x, 250 Hz, Hybrid, 1:64) about a meter away on a desk
with Wi-Fi around, and telemetry on:

| | |
| --- | --- |
| Joystick reports at the computer | About 242 per second, of 242 possible |
| Longest gap in 75 seconds | 24 ms |
| Link quality sent to the transmitter | 100 in 91% of the answers, lowest 96 |

In a later test at close range with telemetry off, all 8625 packets in 35 seconds were received.

## Limitations

- It was tested with **one board and one transmitter**. Other combinations may need changes.
- **Range was not measured.** The link held while the transmitter was carried around, but expect less range than with
  a real receiver. There was no side by side comparison with one.
- **Only ExpressLRS 3.x at 250 Hz.** The dongle does not look for other packet rates.
- For the first 10 to 15 seconds after connecting with telemetry, the transmitter can use half of the packets for its
  own data. The sticks then update about 110 times per second.
- The firmware relies on undocumented parts of the chip and of Espressif's Wi-Fi library, and is tied to ESP-IDF 6.2.
- The servo (PWM) and ESP32-C3 (CRSF) versions of ChiplessLRS are still in the source and compile, but were **not run**
  with the changes made here. For those, use [ChiplessLRS](https://github.com/HoarderSam/ChiplessLRS).

## What is different from ChiplessLRS

- **Every packet at 250 Hz** on the ESP32-S3: a shorter recording, decoded while the rest still arrives.
- **Gain set between packets.** The automatic gain of the chip is made for Wi-Fi and also changes within a packet. In
  a test that alternated between the two, it received 96.5% of the packets, and fixed gains 99.96 to 100%.
- **Better timing and error correction:** late packets after telemetry are found, and damaged ones are decoded with the
  certainty of each bit.
- **Telemetry** on the ESP32-S3.
- 16-bit axes in the layout of the dongle, its behavior on signal loss, and the RGB LED.

## Build it yourself

Install [ESP-IDF 6.2](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/), then in
`esp-sdr-main`:

```
idf.py -B build-joystick -DSDKCONFIG=build-joystick/sdkconfig -DIDF_TARGET=esp32s3 "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.iqb;sdkconfig.defaults.joystick" build
```

Write `build-joystick/esp_sdr.bin` to 0x10000 as above.

### Work on the web flasher

It is a static page without a build step. To try changes, serve it at http://localhost:8000, where flashing works too:

```
python web/site.py
```

Its tests need [Node.js](https://nodejs.org/):

```
node --test web/test/*.test.js
```

A [GitHub workflow](.github/workflows/pages.yml) tests and publishes it when `web/` or `release/` changes on `main`. In a
fork, first set the source to "GitHub Actions" under Settings, Pages.

### Folders

| Folder | Contents |
| --- | --- |
| [esp-sdr-main/](esp-sdr-main/) | Firmware source. The joystick is in `main/targets/esp32s3/`, its decoder in `main/targets/esp32c3/` |
| [release/](release/) | Firmware images |
| [web/](web/) | [Web flasher](#work-on-the-web-flasher) |
| [docs/](docs/) | Pictures for this page |
| [esp32c3-reader/](esp32c3-reader/) | Live radio reader for a computer with an ESP32-C3, unchanged from ChiplessLRS |

## Credits

- [ChiplessLRS](https://github.com/HoarderSam/ChiplessLRS) by HoarderSam: the receiver this is built on
- [ELRS-Dongle](https://github.com/peburke/ELRS-Dongle) by Peter Burke (public domain): the dongle
- [ESP-SDR](https://espargos.net/espsdr/) by ESPARGOS: turns the ESP32's Wi-Fi receiver into a software-defined radio
- [ExpressLRS](https://github.com/ExpressLRS/ExpressLRS): the protocol, and the LED colors
- [gr-lora_sdr](https://github.com/tapparelj/gr-lora_sdr): the LoRa coding tables were checked against it
- [esptool-js](https://github.com/espressif/esptool-js) (Apache-2.0): flashing in the browser
- [Archivo](https://github.com/Omnibus-Type/Archivo) (OFL-1.1): the typeface of the web flasher
- [TinyUSB](https://github.com/hathach/tinyusb) (MIT license): USB
- The [ESP32-C3 reader](esp32c3-reader/) by misaelzapata: the two-bank recording method
- [esp32-iq-tx](https://github.com/whstudio123/esp32-iq-tx): the register use of the transmitter

This project is not affiliated with ExpressLRS, HoarderSam, ESPARGOS, Espressif or RadioMaster.

The changes were largely written by Claude (Anthropic) and tested on real hardware by the owner of this repository.
ChiplessLRS was developed with help from ChatGPT Codex and Claude.

## License

GPL-3.0, see [LICENSE](LICENSE). ESP-SDR and ChiplessLRS are licensed under the GPL-3.0. This is a modified version of
ChiplessLRS, changed in December 2026, under the same license.
