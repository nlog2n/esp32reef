#pragma once

#include "esp_err.h"
#include "lvgl.h"

/* Call with the BSP display lock held. */
esp_err_t screen_capture_init(lv_display_t *display, lv_indev_t *touch);
