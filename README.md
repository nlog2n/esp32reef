# esp32clock

English | [简体中文](README_CN.md)

A clock for the **Espressif ESP32-P4-Function-EV-Board** (with the 7-inch 1024×600 HMI sub-board).

- Four clock faces, swipe left/right to switch (choice is remembered): Flip
  (Gluqlo-style animated digits), Digital, Classic (analog) and Diver (analog,
  luminous markers, 60-minute bezel, date window).
- Wi-Fi 6 through the on-board ESP32-C6 (ESP-Hosted), SNTP time sync.
- Long-press the clock for Settings: Wi-Fi scan/connect with an on-screen
  keyboard, saved networks; Display (brightness 5-100%, night auto-dim
  22:00-07:00 capped at 10%, clock face); Time zone (12 fixed-offset zones,
  default UTC+8, no daylight saving).


## 1. Hardware

| Item | Value |
| --- | --- |
| Board | ESP32-P4-Function-EV-Board V1.6 (chip rev v3.1) |
| Screen | ESP32-P4-HMI-SubBoard V1.2, 7" 1024×600, EK79007 + GT911 touch |
| Wiring | FPC cable **plus two jumpers**: sub-board `RST_LCD` → J1 `GPIO27`, `PWM` → J1 `GPIO26`. Without them the screen stays black. |
| Power | Single USB-C cable, see [1.1](#11-single-cable-power) |
| Wi-Fi | On-board ESP32-C6 via ESP-Hosted (SDIO) |
| Firmware | Plain single app, built and flashed with `idf.py` |
| UI framework | LVGL 9 |
| ESP-IDF | v6.1.1 |

### 1.1 Single-cable power

By default the board and the screen each use their own USB cable. The
[user guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32p4/esp32-p4-function-ev-board/user_guide.html#hardware-setup)
recommends a separate cable for the sub-board, but allows powering it from the
main board's 5 V pins instead. This works here (verified on V1.6 + sub-board V1.2).

Four jumper wires from the sub-board **J6** header to the main board **J1** header:

| Sub-board J6 | Main board J1 | Purpose |
| --- | --- | --- |
| `5V` | `5V` (pin 2 or 4, bottom two rows) | Power |
| `GND` | any `GND` (e.g. pin 6, third row from the bottom) | Ground |
| `RST_LCD` | `GPIO27` | Panel reset |
| `PWM` | `GPIO26` | Backlight PWM |

The other J6 pins (`UP/DN`, `SHLR`, `INT_TP`, `RST_TP`) stay unconnected. The
FPC cable carries data only, not power.

Steps: power off, remove the USB cable from the sub-board, wire as above, make
sure 5 V/GND are not swapped or on 3V3, then connect one USB-C cable to the
main board.

Notes:
- Use a good data-capable cable. Prefer a 5 V/2 A (or better) charger on any
  of the board's USB-C ports; a computer USB port may not supply enough current
  for the backlight.
- If the backlight flickers, the board resets or touch misbehaves, the supply
  is too weak: switch to a stronger charger or go back to two cables.
- The guide gives no current figure for the screen, and does not say whether
  the J1 5 V pins are input or output. Check the
  [sub-board schematic](https://dl.espressif.com/dl/schematics/esp32-p4-function-ev-board-lcd-subboard-schematics.pdf)
  if in doubt.


## 2. Development notes

### 2.1 Choosing a BSP

The official BSP from the ESP Component Registry is
`espressif/esp32_p4_function_ev_board` (v5.2.3, requires ESP-IDF ≥ 5.4). It includes:

- Display: `ek79007` (1024×600), `ili9881c` (800×1280), `lt8912b` (HDMI)
- Touch: GT911
- Audio, SD card, USB, camera

The BSP has no Wi-Fi: the P4 has no on-chip radio, Wi-Fi 6 comes from the
external ESP32-C6 and needs `esp_hosted` separately.

### 2.2 Verify the hardware: run the official BSP example first

```sh
idf.py create-project-from-example "espressif/esp32_p4_function_ev_board:display"
idf.py set-target esp32p4
idf.py build flash monitor
```

This confirms the toolchain, BSP and board work before touching app code.

### 2.3 Screen wiring

`RST_LCD` and `PWM` on the ESP32-P4-HMI-SubBoard (LCD adapter) are brought out
to pin headers and **must be jumpered to the main board**:

- `RST_LCD` → main board J1 `GPIO27` (panel reset)
- `PWM` → main board J1 `GPIO26` (backlight PWM)

Without them the panel is never reset and the backlight PWM floats, so
everything initializes successfully but nothing is displayed. After wiring,
the red/green/blue/white test pattern cycles normally.

### 2.4 Wi-Fi and SNTP

`net/wifi_service.c` uses the standard `esp_wifi` / `esp_netif` APIs (scan,
connect, store up to 16 networks in NVS, auto-reconnect, SNTP):

- Add the dependency `espressif/esp_wifi_remote`, which pulls in `esp_hosted`.
  Default SDIO pins match the Function EV Board (CLK18 CMD19 D0–D3 14–17, reset GPIO54).
- Until time is synced, the clock page shows a status line at the bottom:
  Connecting / Synchronizing / a hint to long-press for Settings.

### 2.5 Settings UI

Built with LVGL (`settings/settings_ui.c`):

- **Long-press** the clock to open Settings; the menu has Wi-Fi, Display and Time zone.
- **Wi-Fi page:** scan list (signal strength, Saved / Connected / Open / Password
  required), Refresh, tap a network to connect.
- **Password page:** password-mode text box + on-screen keyboard, 8–63 characters
  or 64 hex digits, cleared when leaving the page.
- **Brightness:** 5%–100% slider, written to NVS on release or Back, kept across reboots.

### 2.6 Other tweaks

- The firmware exceeds the default 1 MB partition, so it uses 16 MB flash with the
  `SINGLE_APP_LARGE` partition table (app partition 0x177000).
- LVGL fonts Montserrat 20/24/28/32 are enabled; the default size 14 is too
  small at 1024×600.


## 3. Build and flash

Requires ESP-IDF v6.1.1 (v5.4+ should work).

```sh
source ~/.espressif/tools/activate_idf_v6.1.1.sh   # adjust to your install path
idf.py set-target esp32p4
idf.py menuconfig          # optional: esp32 clock -> initial Wi-Fi SSID/password
idf.py -p <PORT> flash monitor
```

Wi-Fi can also be chosen on the device (long-press → Wi-Fi).

- Use the board's **UART** USB-C port. On macOS the serial port looks like `/dev/cu.usbmodemXXXX`.
- If it won't connect: hold BOOT, press RESET, then release BOOT.
- `monitor` holds the serial port and blocks flashing; press `Ctrl+]` to exit first.
- Boards ≤ V1.4 (chip revision < v3.0) need `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`
  in `sdkconfig.defaults`.
- This port is verified on a V1.6 board.


## 4. Known limitations and next steps

- Time zones are fixed offsets only (12 zones, no daylight saving).
- The firmware is about 1.3 MB and the app partition has about 10% free; enlarge
  the partition before adding features.
- The build shows LVGL deprecation warnings (`lv_list`, `lv_obj_add_flag`, etc.); they don't affect function.
- `sdkconfig` may contain the Wi-Fi password set in menuconfig; it is in `.gitignore`. Do not commit it.
- Works with the HMI sub-board for Function EV Board V1.2/1.3, tested on a V1.6 main board.
