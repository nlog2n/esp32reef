#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "lvgl.h"

/* Builds every clock view on `screen` (LVGL lock held) and shows the saved one. */
bool clock_views_create(lv_obj_t *screen);
/* Feed local broken-down time; cheap to call every frame. */
void clock_views_update(const struct tm *local, uint64_t frame_ms);
/* True once a valid time has been drawn. */
bool clock_views_ready(void);
/* Switch view by delta (+1 next, -1 previous, wraps) and persist the choice. */
void clock_views_step(int delta);
/* Show a specific view and persist the choice. */
void clock_views_select(int view);
