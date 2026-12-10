#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int16_t x, y;
    bool tail;
} fish_shape_point_t;

typedef enum {
    FISH_PAINT_FIXED,
    FISH_PAINT_BODY,
    FISH_PAINT_FIN,
    FISH_PAINT_MARKING,
    FISH_PAINT_BACK,
    FISH_PAINT_BELLY,
} fish_paint_t;

typedef struct {
    uint32_t body, fin, marking;
} fish_palette_t;

typedef struct {
    const fish_shape_point_t *points;
    size_t count;
    fish_paint_t paint;
    uint32_t color;
    uint8_t opacity;
    bool lines, fin_flutter;
} fish_shape_layer_t;

typedef struct {
    const fish_shape_point_t *body;
    size_t body_count;
    const fish_shape_layer_t *layers;
    size_t layer_count;
    fish_shape_point_t eye, mouth;
    fish_paint_t eye_paint;
    uint32_t eye_color;
    int tail_sway, tail_extension_hundredths;
    int half_width, half_height;
} fish_shape_t;
