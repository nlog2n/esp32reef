# Aquarium

The aquarium opens at startup and after every reboot. Swipe from the first or last clock view to enter it. While it is open, drags adjust the camera instead of navigating between pages.

## Navigation and interaction

- Swipe horizontally from the first or last clock view to enter the aquarium.
- Drag in any direction inside the aquarium to orbit the scene: horizontal movement changes yaw, vertical movement changes pitch, and diagonal movement changes both.
- Tap a fish to show its name, species, kind, size, and pellet count for four seconds.
- Tap open water to drop up to six sinking pellets.
- Long press the aquarium to open Settings.
- Choose **Settings → Clock → Open clock** or **Settings → Aquarium → Open aquarium** to switch applications. Both Open buttons are in the bottom-right corner of their settings page. **Back** on the main Settings page returns to the view you opened it from.

The simulated camera can orbit about 45° left or right and tilt about 36° up or down. It eases toward the selected angle.

The aquarium has a dedicated LVGL object. Its 40 ms animation timer pauses while hidden. The clock's face and timekeeping continue to exist underneath it.

## Rendering

[aquarium.c](main/aquarium/aquarium.c) uses original 2D geometry, depth-based projection, and LVGL draw callbacks.

The scene can contain:

- A dark blue-green gradient background.
- Swaying ribbon plants and leafy stems.
- Coral, rocks, and a shaded pebble floor.
- One to twelve fish and sinking pellets. Four original residents are enabled by default.

Fish are drawn in species-specific local coordinates. Their body, fins, markings, eye, mouth, pitch, direction, and tail motion are transformed together. Plant and scenery layers animate independently.

The projection scales and shifts nearer/farther objects by depth. Depth bands also determine when rocks or plants can overlap a fish. Touch coordinates are projected back into the feeding plane for pellet placement and fish hit testing.

## Fish behavior

Each fish has a species profile, movement profile, palette, spawn position, cruising depth, and animation phase. The four resident fish keep their authored positions and palettes; additional slots receive deterministic positions and colors.

Between feedings, fish:

- Cruise at species-specific horizontal speeds.
- Move toward preferred depths.
- Respect fish-specific home ranges.
- Follow gradual direction and pitch changes.
- Avoid sprite intersections using estimated rotated bounds.

Free-roaming fish may turn near a side wall or continue through it. A fish that continues leaves the frame completely, then enters from the opposite side without changing direction. Fish with a home range turn within their territory. Food pursuit resumes once a crossing fish has re-entered.

When pellets are available, the nearest hungry fish:

1. Picks a nearby pellet.
2. Aims its mouth and pitch toward it.
3. Uses eased cruise/chase speeds.
4. Eats it when mouth and pellet coordinates overlap.
5. Stops chasing when its daily limit is reached.

A satisfied fish leaves food for other residents until appetite resets.

## Growth and persistence

Each profile defines:

- Minimum and maximum body width.
- Width gain per pellet.
- Width loss per hour.
- Daily pellet limit.
- Cruise and chase speeds.

Eating increases size up to the maximum. Size gradually decreases down to the minimum while unfed.

The aquarium stores growth, pellet counts, species IDs, fish names, and the active roster together in NVS under the `aquarium` namespace:

- Species are saved by ID so reordering the catalog leaves the roster intact.
- The default tank has four fish. Settings supports one through twelve.
- Pellet counts reset at local midnight after time synchronization.
- Before synchronization, uptime provides a 24-hour reset fallback.
- Saving the synchronized time allows offline elapsed hours to affect shrinkage after reboot.
- The `growth_v4` snapshot reads existing `growth_v3`, `growth_v2`, and `growth_v1` saves.

## Aquarium JSON data

The aquarium JSON files are compiled at build time by [generate_config.py](tools/generate_config.py).

| File | Purpose |
| --- | --- |
| [fish_catalog.json](config/fish_catalog.json) | Species names, speeds, growth, facts, and optional drawable shape |
| [fish_roster.json](config/fish_roster.json) | Four resident slots, starting sizes, colors, positions, and animation phases |
| [fish_shapes.json](config/fish_shapes.json) | Original resident and reef fish side profiles, markings, and generic fallback shape |
| [tank_profiles.json](config/tank_profiles.json) | Tank backgrounds, flooring, plants, coral, and rocks |

The generator validates ranges and identifiers and fails the build on invalid or inconsistent data.

### Fish catalog

The catalog contains 727 entries, including all 552 fish from the [Reefglass live catalog](https://opethlike.github.io/reefglass-aquarium/). The import preserves the existing species IDs and matches existing fish by scientific name. The `reefglass_id` field records the matching upstream entry. Reefglass metadata comes from [revision 59e7b02](https://github.com/opethlike/reefglass-aquarium/tree/59e7b0211953e295f093ae9aebbe12da3eb41ec6) under the [MIT license](config/REEFGLASS-LICENSE.txt).

The reef drawings use original side-profile geometry and markings, with proportions and colors informed by Reefglass's display. Each imported fish has a profile and palette for both the catalog preview and the animated tank. Other entries without a profile use the generic fish shape.

Movement and growth values are simulation estimates, not biological measurements for the 1024×600 display.

### Fish shapes

Shape coordinates are percentages of body half-width:

- Positive X points toward the nose.
- Positive Y points downward.
- A polygon or line point can be marked as tail-animated.
- The body outline is also used for hit testing.
- Shapes can use body, fin, marking, back, belly, or fixed paint.

To give a species a dedicated shape:

1. Add a shape in `fish_shapes.json`.
2. Set the catalog entry's `shape` field to that shape ID.
3. Optionally add the species to `fish_roster.json` to author its resident defaults.
4. Rebuild and flash the firmware. All other catalog entries continue using the generic shape.

### Tank profiles

Tank profiles include the background, floor, pebble materials, ribbons, stems, coral, and rocks.

`active_profile` in [tank_profiles.json](config/tank_profiles.json) sets the firmware default. Device Settings can switch profiles immediately. The selected profile ID is saved in NVS.

If a later firmware removes the saved profile, the aquarium falls back to `active_profile`. The preview’s glass frame and lighting take cues from the public tank gallery. [eQuarium Plaza](https://equarium.app/en/plaza)

## Aquarium Settings

Long press the aquarium or clock and open **Settings → Aquarium**:

- Open **Fish catalog**. Search by common or scientific name, select a species on the left, check its preview on the right, enter a name, and tap **Add fish**.
- Tap **Next** to review the full roster and remove fish if needed. **Confirm** saves the roster and returns to Aquarium settings. Existing fish retain their growth and feeding history.
- Open **Tank profiles** and select a profile. The preview shows its plants, rocks, coral, and substrate with a glass frame, water surface, and light rays. The selected profile applies and saves immediately.
- Choose **Make fish hungry** to reset today's feeding counts for every fish. Fish sizes and tank scenery stay the same.

## Open issues

### Unexpected return to the clock

An earlier firmware build sometimes returned from the tank to the clock while idle. A reboot is suspected because the aquarium has no idle timeout and that build opened the clock at boot. The current firmware opens the aquarium on startup, so the display alone is insufficient to confirm whether the reset still happens.

To diagnose, leave `idf.py -p <PORT> monitor --no-reset` running while the tank is open. Decode any panic using the ELF for the firmware actually flashed. Capture the lines before the boot banner and look for a brownout, watchdog report, or panic backtrace. The reset cause is still unconfirmed.

### Flicker during feeding

When several fish chase pellets, the LCD may show tearing as the firmware updates its single framebuffer in strips. Individual fish can also snap between facing directions during pursuit, and saving growth to NVS in the animation tick may cause a pause. These are candidate causes.

Compare a USB screen recording with the physical panel during feeding. If the artifact is only visible on the panel, test double buffering with synchronized frame swaps. If the recording shows the same fish motion or stalls, inspect the facing logic and measure the time spent saving growth to NVS.

## Extension notes

- Keep `AQUARIUM_MAX_FISH`, the v4 save layout, renderer, and Settings in sync when changing capacity.
- Keep the resident slot order stable for existing NVS data.
- Build new catalog entries around validated speed, growth, shape, and tank metadata.
- Profile performance because aquarium animation deliberately runs at 40 ms and invalidates only changed regions.
