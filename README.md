# ESP32 Reef

English | [简体中文](README_CN.md)

An ESP-IDF clock and aquarium for the Espressif ESP32-P4-Function-EV-Board with the 7-inch 1024×600 HMI sub-board.

- Three LVGL clock views (Digital, Classic, and Diver) plus an animated [Aquarium](AQUARIUM.md).
- Wi-Fi 6 through the onboard ESP32-C6, ESP-Hosted, and SNTP.
- Touch Settings with Aquarium, Clock, Wi-Fi, Time zone, and Brightness. Aquarium settings include a searchable fish catalog, a named roster of 1–12 fish (four by default), and tank previews with the selected profile’s scenery.
- Long-press to open Settings. Open either app from the bottom-right button on its settings page. In the aquarium, drag to change the view and watch free-roaming fish turn at a side wall or swim out and re-enter from the opposite side.

Clock and aquarium artwork use scene-oriented rendering; standard LVGL widgets are used for controls, text, and Settings. See [ARCHITECTURE.md](ARCHITECTURE.md) for the rendering and ownership details.

For implementation details, see [ARCHITECTURE.md](ARCHITECTURE.md). For aquarium behavior and JSON configuration, see [AQUARIUM.md](AQUARIUM.md).

## Hardware

| Item | Specification |
| --- | --- |
| Main board | ESP32-P4-Function-EV-Board V1.6, chip revision v3.1 |
| HMI sub-board | ESP32-P4-HMI-SubBoard V1.2 |
| Panel | 7-inch EK79007, 1024×600 |
| Touch controller | GT911 |
| Coprocessor Wi-Fi | Onboard ESP32-C6 through ESP-Hosted over SDIO |
| UI | LVGL 9 |
| Firmware framework | ESP-IDF 6.1.1 |

### Required panel wiring

The FPC cable carries display and touch data. The sub-board reset and PWM signals are not carried by that cable and must be jumpered to the main board:

| Sub-board | Main board J1 | Purpose |
| --- | --- | --- |
| `RST_LCD` | `GPIO27` | LCD reset |
| `PWM` | `GPIO26` | Backlight PWM |

Without both jumpers, initialization may succeed while the panel remains blank or the backlight floats.

### Single-cable power

The sub-board J6 header can also be powered from main-board J1. This configuration is verified on V1.6 + V1.2 hardware:

| Sub-board J6 | Main board J1 |
| --- | --- |
| `5V` | `5V` pin 2 or 4 |
| `GND` | Any `GND`, for example pin 6 |
| `RST_LCD` | `GPIO27` |
| `PWM` | `GPIO26` |

Do not swap 5V and GND or connect 5V to 3V3. Use a data-capable USB cable and a 5V/2A-or-better supply. A weak supply can cause screen flicker, reset loops, or touch problems.

## Development setup

1. Install ESP-IDF 6.1.1 or a compatible 5.4+ toolchain.
2. Run the official `espressif/esp32_p4_function_ev_board:display` BSP example first to verify the board, panel, and touch wiring.
3. Configure the project for the ESP32-P4 target.
4. Use `idf.py menuconfig` if build-time Wi-Fi credentials or a custom NTP server are desired.

Example:

```sh
source ~/.espressif/tools/activate_idf_v6.1.1.sh
idf.py set-target esp32p4
idf.py menuconfig
idf.py build
```

The project uses 16 MB flash and a 2 MiB factory app partition defined in [partitions.csv](partitions.csv). The partition layout keeps the original NVS, PHY, and factory app offsets. For an existing build configured with `SINGLE_APP_LARGE`, select the custom partition table in `idf.py menuconfig` before building.

### Recommended hardware test sequence

1. Flash the official board display example and confirm the EK79007 and GT911 initialization.
2. Verify the LCD reset and PWM jumpers.
3. Flash this project and confirm a clock face is visible.
4. Long-press the clock and open **Wi-Fi**.
5. Connect to a network or enter credentials on the on-screen keyboard.
6. Confirm the synchronized time replaces the network-status text.
7. Swipe left through the clock views and aquarium.
8. Drag in any direction in the aquarium to test camera orbit and tap water/fish to test feeding and inspection.

## Build and flash

Connect the board through its UART USB-C port, not only the HMI sub-board port.

```sh
idf.py -p <PORT> flash monitor
```

macOS commonly exposes the UART port as `/dev/cu.usbmodemXXXX`. If flashing cannot start, hold BOOT, press RESET, then release BOOT. Exit the serial monitor with `Ctrl+]` before a second flash attempt.

Boards earlier than V1.5/chip revision v3.0 may require:

```text
CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y
```

in `sdkconfig.defaults`.

Wi-Fi can be configured at build time under **ESP32 Reef** or interactively by long-pressing a clock/aquarium and opening **Wi-Fi**.

## Record the device screen

Connect the ESP32-P4 USB Serial/JTAG port and close any serial monitor using it. From the ESP-IDF Python environment, run:

```sh
python tools/record_screen.py /dev/cu.usbmodem2101 capture.avi --seconds 15
```

Replace the device path if needed. The recorder requests 512×300 JPEG frames while it runs and writes a Motion JPEG AVI file. A ring marks recent touchscreen input in the recording. Press Ctrl+C to save the clip early.

For the next quality test, try `--fps 15` at 512×300 and compare a higher firmware JPEG quality setting with the current value of 78. Check motion smoothness and color around fish outlines, text, and water gradients.

## Project layout

```text
main/
  main.c                 application startup and page navigation
  clock/                 clock preferences and face renderers
  aquarium/              aquarium simulation and renderer
  net/                   Wi-Fi profiles and ESP-Hosted service
  settings/              brightness, Settings UI, and shared screen/time constants
config/                  aquarium JSON source data
tools/                   aquarium data generator and USB screen recorder
build/                   generated ESP-IDF build output
```

The aquarium JSON files are compiled by [tools/generate_config.py](tools/generate_config.py). Rebuild after editing a catalog or tank profile.

## Known limitations

- Time zones use fixed offsets; daylight saving is not implemented.
- LVGL may emit deprecation warnings for older list/object APIs.
- `sdkconfig` can contain menuconfig Wi-Fi credentials and must not be committed.
- Aquarium profiles and catalog entries require a firmware rebuild and flash.
- The build currently leaves limited free app-partition space; enlarge the partition before substantial new features.
