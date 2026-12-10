#pragma once

#include "lvgl.h"
#include "fish_shape.h"

void aquarium_create(lv_obj_t *screen);
void aquarium_show(bool visible);
bool aquarium_is_visible(void);

fish_palette_t aquarium_fish_palette(size_t species);
uint32_t aquarium_fish_color(fish_palette_t palette, fish_paint_t paint, uint32_t color);

#define AQUARIUM_NAME_LENGTH 24
#define AQUARIUM_NAME_CAPACITY (4 * AQUARIUM_NAME_LENGTH + 1)

typedef struct {
    size_t species;
    int original_slot; /* -1 for a new fish */
    char name[AQUARIUM_NAME_CAPACITY];
} aquarium_fish_entry_t;

size_t aquarium_fish_count(void);
aquarium_fish_entry_t aquarium_get_fish(unsigned slot);
bool aquarium_save_roster(const aquarium_fish_entry_t *entries, size_t count);
bool aquarium_make_all_fish_hungry(void);

void aquarium_draw_tank_preview(lv_layer_t *layer, const lv_area_t *bounds);
size_t aquarium_current_tank_profile(void);
bool aquarium_set_tank_profile(size_t index);
