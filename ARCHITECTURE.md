# Architecture

This firmware is a plain ESP-IDF application for the ESP32-P4 HMI board. It uses the Espressif board BSP for display/touch startup and LVGL 9 for the UI.

## Startup flow

`app_main()` in [main/main.c](main/main.c):

1. Initializes NVS, ESP-NetIF, and the default ESP event loop.
2. Loads clock preferences.
3. Starts the BSP display.
4. Creates all clock views and the aquarium scene.
5. Creates the Settings overlay and a 40 ms application timer.
6. Initializes the saved/automatic brightness policy.
7. Starts the Wi-Fi/SNTP owner task.

The application timer reads `time(NULL)`, converts it to the selected fixed timezone, and updates only the active clock view. Before time is valid it shows the current network/SNTP status.

## Module ownership

| Module | Responsibility |
| --- | --- |
| [main/main.c](main/main.c) | ESP startup, LVGL page navigation, status line, 40 ms clock tick |
| [main/clock/](main/clock) | Clock preferences, four clock views, analog hands, digital bitmap rendering, flip animation |
| [main/aquarium/](main/aquarium) | Aquarium scene, fish AI, feeding, growth, depth projection, NVS aquarium state |
| [main/net/](main/net) | Wi-Fi credential storage, ESP-Hosted station owner, scan/connect/SNTP coordination |
| [main/settings/](main/settings) | Display brightness, LVGL Settings UI, shared screen geometry and valid-time threshold |
| [config/](config) | Source JSON for fish, shapes, and tank profiles |

## Clock and navigation

[clock_views.c](main/clock/clock_views.c) creates all four clock roots once and hides inactive views. The active view is selected and persisted in NVS.

The clock uses the same scene-oriented principle as the aquarium, but not a single monolithic renderer. Continuously changing artwork uses canvas buffers or LVGL drawing primitives, while discrete controls and text remain regular LVGL widgets. Flip and Digital are pixel-rendered canvases; Classic and Diver are composed from persistent LVGL lines, circles, and labels. Settings and navigation indicators remain ordinary widgets.

```text
Flip -> Digital -> Classic -> Diver -> Aquarium -> Flip
```

Navigation belongs to [main/main.c](main/main.c):

- Horizontal gestures on clock views navigate between them and enter the aquarium from either end.
- In the aquarium, any drag controls the bounded camera orbit: horizontal movement changes yaw and vertical movement changes pitch.
- Clock/aquarium long press opens Settings.
- **Open clock** and **Open aquarium** sit at the bottom right of their respective Settings pages. **Back** on the main Settings page restores the source view.

The aquarium timer is paused while hidden. All clock rendering calls from the main timer run under the LVGL display lock.

### Clock view rendering

- Flip uses 448×224 RGB565 PSRAM pixels and [flip_face.c](main/clock/flip_face.c) for digit glyphs and 600 ms card transitions.
- Digital uses a 360×152 RGB565 buffer and direct digit-mask drawing.
- Classic and Diver use LVGL lines and circles for hands, ticks, numbers, and a Diver date window.

## Aquarium

[aquarium.c](main/aquarium/aquarium.c) owns the aquarium scene. It keeps fish, pellets, growth, tank profile, camera state, touch state, and NVS snapshots in static module state.

The scene uses LVGL drawing callbacks and a 40 ms timer:

- Invalidates only fish, pellet, plant, and ripple regions while animating.
- Paints floor, depth bands, scenery, fish, and pellets in depth order.
- Projects scenery and fish by depth.
- Uses the inverse projection for touch-to-world pellet placement.
- Separates fish using rotated sprite bounds. When a free-roaming fish chooses to pass through a wall, those bounds and the current camera projection determine when its sprite is fully off-screen. It then re-enters at the opposite side with its heading and velocity intact.
- Reuses the scenery draw routines for the tank profile preview. The preview uses a fixed viewport and adds glass framing, the water surface, and light rays.

Aquarium behavior is described in [AQUARIUM.md](AQUARIUM.md).

## Data generation

The CMake component runs [generate_config.py](main/aquarium/generate_config.py) whenever aquarium JSON or generator inputs change. Catalog entries default to the generic shape when no dedicated `shape` is specified; the generated C file is compiled as part of the main component.

Inputs:

- `config/fish_catalog.json`
- `config/fish_roster.json`
- `config/fish_shapes.json`
- `config/tank_profiles.json`

The generator validates ranges and identifiers, resolves shape/roster relationships, and emits fish, shape, resident, and tank-profile tables. Invalid JSON fails the build instead of producing partially valid firmware data.

## Settings

Settings offers Aquarium, Clock, Wi-Fi, Time zone, and Brightness. Aquarium contains Fish catalog and Tank profiles. The searchable fish catalog stages named fish in a roster of 1–12 entries and saves it when the user taps **Confirm**. Selecting a tank profile applies and saves it immediately. [Settings implementation](main/settings/settings_ui.c)

The Settings UI never directly controls Wi-Fi or storage drivers:

- Wi-Fi commands are queued to the network owner task.
- NVS updates are handled by preference, profile, brightness, or aquarium modules.
- Clock view, brightness, and timezone changes update live state immediately.

Wi-Fi and list state are read through snapshots at 200 ms intervals. This keeps ESP-IDF driver calls and NVS operations outside the LVGL task.

## Wi-Fi and time

[wifi_service.c](main/net/wifi_service.c) owns the ESP-Hosted station in a dedicated FreeRTOS task.

The task:

1. Loads up to 16 credentials from NVS.
2. Imports build-time credentials once when configured.
3. Starts the station and SNTP.
4. Receives nonblocking scan/connect commands.
5. Handles 20-second connection timeouts and reconnect scheduling.
6. Saves successful credentials.
7. Publishes a mutex-protected snapshot for Settings and the clock-status line.

The ESP32-P4 has no onboard radio, so ESP-Hosted uses the onboard ESP32-C6. Application state remains separate from the ESP-IDF Wi-Fi driver state.

Before synchronization, the status line reports connecting, synchronizing, disconnected, or Settings guidance. After synchronization, the fixed UTC offset from [clock_prefs.c](main/clock/clock_prefs.c) is applied to the `time_t` value.

## Persistence

| NVS namespace/key | Data |
| --- | --- |
| `clock_prefs` / `face`, `zone`, `autodim` | Selected view, fixed timezone, night dimming |
| `clock_display` / `brightness` | Saved user brightness |
| `clock_wifi` / `profiles` | Up to 16 Wi-Fi credentials |
| `aquarium` / `growth_v4` | Active roster, species IDs, fish names, growth, pellet counts, saved time |
| `aquarium` / `growth_v3`, `growth_v2`, `growth_v1` | Earlier snapshot formats readable by the current firmware |
| `aquarium` / `tank_profile` | Selected tank-profile ID |

Roster confirmation saves one complete aquarium snapshot. Tank profile selection writes the selected profile ID. Both check the NVS commit result. Brightness writes on slider release/Back, while runtime night dimming leaves the saved value unchanged.

## Threading and locking

LVGL owns UI objects and rendering callbacks. The Wi-Fi owner task owns ESP Wi-Fi state and sends snapshots through mutexes and queues. NVS operations that apply through these modules are kept out of rendering callbacks where practical.

The key synchronization boundaries are:

- Wi-Fi command queue: LVGL to network task.
- Wi-Fi snapshot mutex: network task to LVGL.
- ESP event handlers: IP/Wi-Fi state to atomic and snapshot state.
- LVGL timer/display lock: clock and Settings updates.

## Build configuration

The component registration in [main/CMakeLists.txt](main/CMakeLists.txt) includes:

- The ESP32-P4 BSP component.
- ESP Wi-Fi remote/Hosted dependencies.
- ESP Wi-Fi, event, NetIF, NVS, timer, and LCD requirements.
- Aquarium generated-source custom build rules.

Project defaults select ESP32-P4, 16 MB flash, PSRAM, 1000 Hz FreeRTOS, RGB565-compatible LVGL display support, and Montserrat 20/24/28/32 fonts.
