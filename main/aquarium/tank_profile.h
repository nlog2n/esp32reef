#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int x, height, lean;
} tank_ribbon_t;

typedef struct {
    int x, height;
    float phase;
} tank_stem_t;

typedef struct {
    int x, floor_offset, direction;
} tank_coral_t;

typedef struct {
    int x, floor_offset, width, height;
} tank_rock_t;

typedef struct {
    const char *id, *name;
    uint32_t background_top, background_bottom;
    int floor_y;
    uint32_t floor_color, pebble_shadow;
    const uint32_t *pebble_colors;
    size_t pebble_count;

    bool slim_ribbons;
    uint32_t ribbon_shade, ribbon_light, secondary_shade, secondary_light;
    uint32_t stalk_color, leaf_light, leaf_shade;
    const tank_ribbon_t *ribbons;
    size_t ribbon_count;
    const tank_stem_t *stems;
    size_t stem_count;

    uint32_t coral_base, coral_tip;
    const tank_coral_t *corals;
    size_t coral_count;
    uint32_t rock_colors[4];
    const tank_rock_t *rocks;
    size_t rock_count;
} tank_profile_t;

extern const tank_profile_t aquarium_tank_profiles[];
extern const size_t aquarium_tank_profile_count;
extern const size_t aquarium_default_tank_profile;
