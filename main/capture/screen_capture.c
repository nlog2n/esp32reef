#include "screen_capture.h"

#include <stdlib.h>
#include <string.h>
#include "app_config.h"
#include "bsp/esp-bsp.h"
#include "driver/jpeg_encode.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_crc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define CAPTURE_SCALE 2
#define CAPTURE_WIDTH (APP_SCREEN_W / CAPTURE_SCALE)
#define CAPTURE_HEIGHT (APP_SCREEN_H / CAPTURE_SCALE)
#define FRAME_BYTES (CAPTURE_WIDTH * CAPTURE_HEIGHT * sizeof(uint16_t))
#define MAX_JPEG_BYTES (128 * 1024)
#define CAPTURE_IDLE_MS 2000
#define TOUCH_HOLD_MS 250

static const char *TAG = "screen_capture";
static const char request[] = "ESP32VIEW?";
static const uint8_t frame_magic[8] = {0x1B, 'E', 'S', 'P', 'J', 'P', 'G', 1};

static lv_display_t *s_display;
static lv_indev_t *s_touch;
static lv_display_flush_cb_t s_flush;
static jpeg_encoder_handle_t s_encoder;
static uint16_t *s_pixels, *s_input;
static uint8_t *s_jpeg;
static size_t s_input_size, s_jpeg_size;
/* The flush hook and these fields share the BSP display lock. */
static uint64_t s_capture_until, s_touch_until;
static lv_point_t s_touch_point;
static bool s_ready;

static void capture_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    if (app_uptime_ms() < s_capture_until) {
        int x0 = area->x1 - lv_display_get_offset_x(display);
        int y0 = area->y1 - lv_display_get_offset_y(display);
        int x1 = x0 + lv_area_get_width(area) - 1;
        int y1 = y0 + lv_area_get_height(area) - 1;
        const lv_draw_buf_t *buffer = lv_display_get_buf_active(display);
        bool partial = lv_display_get_render_mode(display) == LV_DISPLAY_RENDER_MODE_PARTIAL;
        int source_x = partial ? x0 : 0;
        int source_y = partial ? y0 : 0;
        int x_start = LV_MAX(0, x0);
        int y_start = LV_MAX(0, y0);
        x_start += x_start % CAPTURE_SCALE;
        y_start += y_start % CAPTURE_SCALE;

        for (int y = y_start; y <= LV_MIN(y1, APP_SCREEN_H - 1); y += CAPTURE_SCALE) {
            const uint16_t *row = (const uint16_t *)(pixels + (y - source_y) * buffer->header.stride);
            uint16_t *out = s_pixels + (y / CAPTURE_SCALE) * CAPTURE_WIDTH;
            for (int x = x_start; x <= LV_MIN(x1, APP_SCREEN_W - 1); x += CAPTURE_SCALE)
                out[x / CAPTURE_SCALE] = row[x - source_x];
        }
        if (lv_display_flush_is_last(display)) s_ready = true;
    }
    s_flush(display, area, pixels);
}

static void track_touch(lv_timer_t *timer)
{
    (void)timer;
    uint64_t now = app_uptime_ms();
    if (now >= s_capture_until || !s_touch || lv_indev_get_state(s_touch) != LV_INDEV_STATE_PRESSED)
        return;

    lv_indev_get_point(s_touch, &s_touch_point);
    s_touch_until = now + TOUCH_HOLD_MS;
}

static void mark_touch(void)
{
    int cx = s_touch_point.x / CAPTURE_SCALE;
    int cy = s_touch_point.y / CAPTURE_SCALE;
    for (int y = LV_MAX(0, cy - 9); y <= LV_MIN(CAPTURE_HEIGHT - 1, cy + 9); y++) {
        for (int x = LV_MAX(0, cx - 9); x <= LV_MIN(CAPTURE_WIDTH - 1, cx + 9); x++) {
            int dx = x - cx, dy = y - cy;
            int radius_sq = dx * dx + dy * dy;
            if (radius_sq >= 25 && radius_sq <= 81)
                s_input[y * CAPTURE_WIDTH + x] = radius_sq >= 64 ? 0x0024 : 0x07FF;
        }
    }
}

static bool copy_frame(void)
{
    for (int attempt = 0; attempt < 80; attempt++) {
        if (!bsp_display_lock(25)) continue;
        uint64_t now = app_uptime_ms();
        if (now >= s_capture_until) {
            s_ready = false;
            s_touch_until = 0;
            lv_obj_invalidate(lv_display_get_screen_active(s_display));
        }
        s_capture_until = now + CAPTURE_IDLE_MS;
        bool ready = s_ready;
        if (ready) {
            memcpy(s_input, s_pixels, FRAME_BYTES);
            if (now < s_touch_until) mark_touch();
        }
        bsp_display_unlock();
        if (ready) return true;
        vTaskDelay(pdMS_TO_TICKS(10) + 1);
    }
    return false;
}

static bool send_bytes(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    while (size) {
        size_t chunk = LV_MIN(size, 1024);
        if (usb_serial_jtag_write_bytes(bytes, chunk, pdMS_TO_TICKS(250)) != chunk)
            return false;
        bytes += chunk;
        size -= chunk;
    }
    return true;
}

static void send_frame(void)
{
    if (!copy_frame()) return;
    const jpeg_encode_cfg_t config = {
        .width = CAPTURE_WIDTH, .height = CAPTURE_HEIGHT,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565, .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = 78,
    };
    uint32_t size;
    esp_err_t err = jpeg_encoder_process(s_encoder, &config, (const uint8_t *)s_input, s_input_size,
                                         s_jpeg, s_jpeg_size, &size);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "JPEG capture failed: %s", esp_err_to_name(err));
        return;
    }
    uint32_t metadata[] = {size, esp_crc32_le(0, s_jpeg, size)};
    if (send_bytes(frame_magic, sizeof(frame_magic)) && send_bytes(metadata, sizeof(metadata)))
        send_bytes(s_jpeg, size);
}

static void capture_task(void *arg)
{
    (void)arg;
    size_t matched = 0;
    for (;;) {
        uint8_t byte;
        if (usb_serial_jtag_read_bytes(&byte, 1, pdMS_TO_TICKS(1000)) != 1) {
            matched = 0;
            continue;
        }
        if (byte != request[matched]) {
            matched = byte == request[0] ? 1 : 0;
            continue;
        }
        if (++matched == sizeof(request) - 1) {
            matched = 0;
            send_frame();
        }
    }
}

esp_err_t screen_capture_init(lv_display_t *display, lv_indev_t *touch)
{
    if (!display || lv_display_get_color_format(display) != LV_COLOR_FORMAT_RGB565 ||
        lv_display_get_horizontal_resolution(display) != APP_SCREEN_W ||
        lv_display_get_vertical_resolution(display) != APP_SCREEN_H ||
        !lv_display_get_flush_cb(display))
        return ESP_ERR_NOT_SUPPORTED;

    const jpeg_encode_memory_alloc_cfg_t input_config = {.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER};
    const jpeg_encode_memory_alloc_cfg_t output_config = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
    const jpeg_encode_engine_cfg_t engine_config = {.timeout_ms = 100};
    usb_serial_jtag_driver_config_t usb_config = {.rx_buffer_size = 512, .tx_buffer_size = 4096};
    esp_err_t err = ESP_ERR_NO_MEM;
    s_pixels = heap_caps_calloc(1, FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_input = jpeg_alloc_encoder_mem(FRAME_BYTES, &input_config, &s_input_size);
    s_jpeg = jpeg_alloc_encoder_mem(MAX_JPEG_BYTES, &output_config, &s_jpeg_size);
    if (!s_pixels || !s_input || !s_jpeg) goto cleanup;

    err = jpeg_new_encoder_engine(&engine_config, &s_encoder);
    if (err != ESP_OK) goto cleanup;
    err = usb_serial_jtag_driver_install(&usb_config);
    if (err != ESP_OK) goto cleanup;

    s_display = display;
    s_touch = touch;
    s_flush = lv_display_get_flush_cb(display);
    lv_timer_t *touch_timer = lv_timer_create(track_touch, 25, NULL);
    if (!touch_timer || xTaskCreate(capture_task, "screen_capture", 4096, NULL, 2, NULL) != pdPASS) {
        if (touch_timer) lv_timer_delete(touch_timer);
        usb_serial_jtag_driver_uninstall();
        err = ESP_ERR_NO_MEM;
        goto cleanup;
    }
    usb_serial_jtag_vfs_use_driver();
    lv_display_set_flush_cb(display, capture_flush);
    return ESP_OK;

cleanup:
    if (s_encoder) jpeg_del_encoder_engine(s_encoder);
    free(s_jpeg);
    free(s_input);
    free(s_pixels);
    return err;
}
