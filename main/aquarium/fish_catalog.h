#pragma once

#include <stddef.h>
#include <stdint.h>
#include "fish_shape.h"

typedef enum {
    WHALE,
    YELLOW_REEF_FISH,
    GOLDFISH,
    CLOWNFISH,
    RUMMY_NOSE_TETRA,
    FISH_BUILTIN_SPECIES_COUNT,
} fish_species_t;

typedef struct {
    float stroke_hz, pulse, body_wave, fin_flutter;
    int depth_range, home_radius;
} fish_swim_profile_t;

typedef struct {
    const char *id;
    const fish_shape_t *shape;
    const char *source_id;
    const char *common_name;
    const char *scientific_name;
    const char *kind;
    const char *water;
    const char *swimming;
    const char *water_layer;
    const char *social;
    uint8_t min_group;
    float adult_length_cm;
    int min_size, max_size;
    float growth_per_pellet, shrink_per_hour;
    uint8_t daily_limit;
    float cruise_speed, chase_speed;
    fish_swim_profile_t motion;
    fish_palette_t palette;
    bool has_palette;
    uint8_t art_height_percent;
} fish_profile_t;

/* Size and growth use on-screen body half-width in pixels. Speeds are px/s. */
extern const fish_profile_t fish_catalog[];
extern const size_t fish_catalog_count;

#define AQUARIUM_RESIDENT_COUNT 4
#define AQUARIUM_MAX_FISH 12
#define AQUARIUM_DEFAULT_FISH_COUNT AQUARIUM_RESIDENT_COUNT

typedef struct {
    const char *name;
    size_t species;
    int starting_size;
    uint32_t body, fin, marking;
    int x, y, direction, cruising_depth;
    float phase;
} fish_resident_t;

extern const fish_resident_t fish_roster[AQUARIUM_RESIDENT_COUNT];
