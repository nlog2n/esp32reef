#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "app_config.h"
#include "aquarium.h"
#include "fish_catalog.h"
#include "settings_ui.h"
#include "tank_profile.h"
#include "clock_prefs.h"

#define FRAME_MS 40
#define PELLETS_PER_TAP 6
#define PELLET_COUNT 24
#define PELLET_LIFETIME 440
#define DAY_SECONDS 86400
#define HOUR_MS 3600000.0f
#define MAX_SWIM_PITCH 1.20f
#define FISH_STATUS_MS 4000
#define SPECIES_ID_CAPACITY 40
#define TANK_PROFILE_ID_CAPACITY 48
#define TAU 6.2831853f
#define MAX_ORBIT_YAW 0.79f
#define MAX_ORBIT_PITCH 0.63f
#define ORBIT_YAW_PER_PIXEL 0.0048f
#define ORBIT_PITCH_PER_PIXEL 0.0042f
#define FOOD_DEPTH 0.50f
#define STEM_DEPTH 0.78f
#define RIBBON_DEPTH 0.56f
#define DEPTH_BANDS 4

typedef enum { WALL_NONE, WALL_TURN, WALL_EXIT, WALL_ENTER } wall_route_t;

typedef struct {
    float x, y, vx, vy;
    float depth;
    float phase;
    int size;
    fish_palette_t palette;
    int direction, cruising_depth, bite_frames, home_x;
    wall_route_t wall_route;
    int wall_direction;
    float pitch, pitch_sin, pitch_cos;
    float stroke_phase, stroke_power;
    size_t species;
    const char *name;
} fish_t;

typedef struct {
    float x, y, drift;
    int frames_left;
} pellet_t;

typedef struct {
    float size;
    uint8_t pellets_today;
} growth_state_t;

typedef struct {
    int64_t saved_at;
    uint32_t feeding_day;
    growth_state_t fish[AQUARIUM_MAX_FISH];
} growth_snapshot_t;

typedef struct {
    growth_snapshot_t growth;
    char species_id[AQUARIUM_MAX_FISH][SPECIES_ID_CAPACITY];
    uint8_t fish_count;
} aquarium_snapshot_v3_t;

typedef struct {
    aquarium_snapshot_v3_t roster;
    char names[AQUARIUM_MAX_FISH][AQUARIUM_NAME_CAPACITY];
} aquarium_snapshot_t;

typedef struct {
    int64_t saved_at;
    uint32_t feeding_day;
    growth_state_t fish[AQUARIUM_RESIDENT_COUNT];
} growth_snapshot_v2_t;

typedef struct {
    growth_snapshot_v2_t growth;
    char species_id[AQUARIUM_RESIDENT_COUNT][SPECIES_ID_CAPACITY];
} aquarium_snapshot_v2_t;

static fish_t s_fish[AQUARIUM_MAX_FISH];
static unsigned s_fish_count = AQUARIUM_DEFAULT_FISH_COUNT;
static aquarium_snapshot_t s_saved;
static uint64_t s_growth_at_ms;
static uint64_t s_loaded_at_ms;
static uint64_t s_offline_day_at_ms;
static bool s_growth_dirty;

static pellet_t s_pellets[PELLET_COUNT];
static lv_obj_t *s_tank;
static const tank_profile_t *s_tank_profile;
static lv_obj_t *s_status;
static int s_inspected_fish = -1;
static int s_status_size, s_status_pellets;
static uint64_t s_status_until_ms;
static lv_timer_t *s_timer;
static lv_point_t s_touch_start;
static bool s_touch_moved, s_orbit_drag;
static float s_drag_yaw, s_drag_pitch;
static float s_camera_yaw, s_camera_pitch, s_camera_target_yaw, s_camera_target_pitch;
static float s_camera_sine_yaw, s_camera_sine_pitch;
static float s_camera_yaw_amount, s_camera_pitch_amount;
static int s_touch_fish;
static float s_phase;
static lv_point_t s_ripple;
static int s_ripple_age;

/* Each depth plane has an affine projection so taps can use its exact inverse. */
typedef struct {
    float scale_x, scale_y, shift_x;
    float shift_y;
} view_plane_t;

static view_plane_t view_plane(float depth)
{
    float near = 0.5f - depth;
    return (view_plane_t){
        1.0f + (0.025f + near * 0.16f) * s_camera_yaw_amount,
        1.0f + (0.025f + near * 0.18f) * s_camera_pitch_amount,
        near * s_camera_sine_yaw * 250.0f,
        near * s_camera_sine_pitch * 180.0f,
    };
}

static lv_point_t project(view_plane_t plane, float x, float y)
{
    const float cx = (APP_SCREEN_W - 1) * 0.5f, cy = (APP_SCREEN_H - 1) * 0.5f;
    return (lv_point_t){
        (int)lroundf(cx + (x - cx) * plane.scale_x + plane.shift_x),
        (int)lroundf(cy + (y - cy) * plane.scale_y + plane.shift_y),
    };
}

static void unproject(view_plane_t plane, lv_point_t point, float *x, float *y)
{
    const float cx = (APP_SCREEN_W - 1) * 0.5f, cy = (APP_SCREEN_H - 1) * 0.5f;
    *x = cx + (point.x - cx - plane.shift_x) / plane.scale_x;
    *y = cy + (point.y - cy - plane.shift_y) / plane.scale_y;
}

static int depth_band(float depth)
{
    return LV_MIN(DEPTH_BANDS - 1, (int)(depth * DEPTH_BANDS));
}

static float decoration_depth(int offset)
{
    return LV_CLAMP(0.14f, 0.82f - offset * 0.025f, 0.83f);
}

static void rounded_rect(lv_layer_t *layer, int x, int y, int w, int h,
                         uint32_t color, int radius)
{
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = lv_color_hex(color);
    rect.radius = radius;
    lv_area_t area = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &rect, &area);
}

static void triangle(lv_layer_t *layer, int x1, int y1, int x2, int y2,
                     int x3, int y3, uint32_t color)
{
    lv_draw_triangle_dsc_t shape;
    lv_draw_triangle_dsc_init(&shape);
    shape.p[0] = (lv_point_precise_t){x1, y1};
    shape.p[1] = (lv_point_precise_t){x2, y2};
    shape.p[2] = (lv_point_precise_t){x3, y3};
    shape.color = lv_color_hex(color);
    lv_draw_triangle(layer, &shape);
}

/* Fish geometry is expressed as percentages of the body half-length. */
static lv_point_t fish_point(const fish_t *fish, int x, int y)
{
    float scale = fish->size / 100.0f;
    return project(view_plane(fish->depth),
                   fish->x + fish->direction * (x * fish->pitch_cos - y * fish->pitch_sin) * scale,
                   fish->y + (x * fish->pitch_sin + y * fish->pitch_cos) * scale);
}

static float body_wave(const fish_t *fish, float x)
{
    const fish_swim_profile_t *motion = &fish_catalog[fish->species].motion;
    float rear = LV_CLAMP(0.0f, (15.0f - x) / 115.0f, 1.0f);
    return motion->body_wave * fish->stroke_power * rear * rear *
           sinf(fish->stroke_phase - rear * 2.7f);
}

static lv_point_t fish_layer_point(const fish_t *fish, fish_shape_point_t point,
                                  int tail_offset, float flutter)
{
    int x = point.x + (point.tail ? tail_offset : 0);
    int y = point.y * fish_catalog[fish->species].art_height_percent / 100;
    return fish_point(fish, x, y + (int)body_wave(fish, x) + (int)flutter);
}

static void draw_fish_layer(lv_layer_t *layer, const fish_t *fish,
                            const fish_shape_layer_t *part, uint32_t color, int tail_offset, float flutter)
{
    if (part->lines) {
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_hex(color);
        line.opa = part->opacity;
        line.width = 1;
        for (size_t i = 0; i < part->count; i += 2) {
            lv_point_t a = fish_layer_point(fish, part->points[i], tail_offset, flutter);
            lv_point_t b = fish_layer_point(fish, part->points[i + 1], tail_offset, flutter);
            line.p1 = (lv_point_precise_t){a.x, a.y};
            line.p2 = (lv_point_precise_t){b.x, b.y};
            lv_draw_line(layer, &line);
        }
        return;
    }

    lv_point_t first = fish_layer_point(fish, part->points[0], tail_offset, flutter);
    lv_point_t previous = fish_layer_point(fish, part->points[1], tail_offset, flutter);
    for (size_t i = 2; i < part->count; i++) {
        lv_point_t next = fish_layer_point(fish, part->points[i], tail_offset, flutter);
        triangle(layer, first.x, first.y, previous.x, previous.y, next.x, next.y, color);
        previous = next;
    }
}

static bool fish_body_contains(const fish_t *fish, lv_point_t point)
{
    float world_x, world_y;
    unproject(view_plane(fish->depth), point, &world_x, &world_y);
    float dx = (world_x - fish->x) * fish->direction;
    float dy = world_y - fish->y;
    float scale = 100.0f / fish->size;
    float x = (dx * fish->pitch_cos + dy * fish->pitch_sin) * scale;
    float y = (dy * fish->pitch_cos - dx * fish->pitch_sin) * scale - (int)body_wave(fish, x);
    const fish_profile_t *profile = &fish_catalog[fish->species];
    y *= 100.0f / profile->art_height_percent;
    const fish_shape_t *shape = profile->shape;
    const fish_shape_point_t *points = shape->body;
    size_t count = shape->body_count;
    bool inside = false;

    for (size_t i = 0, j = count - 1; i < count; j = i++) {
        const fish_shape_point_t *a = &points[i], *b = &points[j];
        if ((a->y > y) != (b->y > y) &&
            x < a->x + (y - a->y) * (b->x - a->x) / (b->y - a->y)) {
            inside = !inside;
        }
    }
    return inside;
}

static bool rock_covers(lv_point_t point, float fish_depth)
{
    const tank_profile_t *tank = s_tank_profile;
    int band = depth_band(fish_depth);
    for (size_t i = 0; i < tank->rock_count; i++) {
        const tank_rock_t *rock = &tank->rocks[i];
        float depth = decoration_depth(rock->floor_offset);
        if (depth_band(depth) >= band) continue;

        float x, y;
        unproject(view_plane(depth), point, &x, &y);
        float along = (x - rock->x) / rock->width;
        if (along < 0.0f || along > 1.0f) continue;
        float top = along < 0.25f ? along * 4.0f :
                    along < 0.75f ? 1.0f - (along - 0.25f) * 0.4f : (1.0f - along) * 3.2f;
        float foot = tank->floor_y + rock->floor_offset;
        if (y <= foot && y >= foot - rock->height * top) return true;
    }
    return false;
}

static int fish_at(lv_point_t point)
{
    int closest = -1;
    float depth = 1.0f;
    for (unsigned i = 0; i < s_fish_count; i++) {
        if (s_fish[i].depth <= depth && fish_body_contains(&s_fish[i], point)) {
            closest = (int)i;
            depth = s_fish[i].depth;
        }
    }
    return closest >= 0 && rock_covers(point, depth) ? -1 : closest;
}

uint32_t aquarium_fish_color(fish_palette_t palette, fish_paint_t paint, uint32_t color)
{
    switch (paint) {
    case FISH_PAINT_BODY: return palette.body;
    case FISH_PAINT_FIN: return palette.fin;
    case FISH_PAINT_MARKING: return palette.marking;
    case FISH_PAINT_BACK:
        return lv_color_to_u32(lv_color_mix(lv_color_hex(palette.fin), lv_color_hex(palette.body), LV_OPA_60));
    case FISH_PAINT_BELLY:
        return lv_color_to_u32(lv_color_mix(lv_color_hex(palette.marking), lv_color_hex(palette.body), LV_OPA_60));
    case FISH_PAINT_FIXED: return color;
    }
    return color;
}

static void draw_face(lv_layer_t *layer, const fish_t *fish, const fish_shape_t *shape)
{
    lv_point_t eye = fish_layer_point(fish, shape->eye, 0, 0);
    uint32_t eye_color = aquarium_fish_color(fish->palette, shape->eye_paint, shape->eye_color);
    int eye_radius = LV_MAX(2, (int)(fish->size * view_plane(fish->depth).scale_y / 11));
    int eye_width = eye_radius * 2 + 1;
    rounded_rect(layer, eye.x - eye_radius, eye.y - eye_radius,
                 eye_width, eye_width, eye_color, LV_RADIUS_CIRCLE);
    rounded_rect(layer, eye.x - eye_radius + 1, eye.y - eye_radius + 1,
                 eye_width - 2, eye_width - 2, 0x111823, LV_RADIUS_CIRCLE);
    rounded_rect(layer, eye.x, eye.y - 1, 2, 2, 0xF9FCFF, LV_RADIUS_CIRCLE);

    lv_point_t mouth = fish_layer_point(fish, shape->mouth, 0, 0);
    int bite = fish->bite_frames > 0 ? 3 : 1;
    rounded_rect(layer, mouth.x - bite, mouth.y, bite * 2 + 1, bite, fish->palette.fin, LV_RADIUS_CIRCLE);
}

static void draw_fish(lv_layer_t *layer, const fish_t *fish)
{
    const fish_shape_t *shape = fish_catalog[fish->species].shape;
    const fish_swim_profile_t *motion = &fish_catalog[fish->species].motion;
    int beat = (int)(shape->tail_sway * fish->stroke_power * sinf(fish->stroke_phase - 0.8f));
    float flutter = motion->fin_flutter * fish->stroke_power * sinf(fish->stroke_phase * 2.0f);
    int tail_offset = beat - shape->tail_extension_hundredths / fish->size;
    for (size_t i = 0; i < shape->layer_count; i++) {
        const fish_shape_layer_t *part = &shape->layers[i];
        draw_fish_layer(layer, fish, part, aquarium_fish_color(fish->palette, part->paint, part->color),
                        tail_offset, part->fin_flutter ? flutter : 0);
    }
    draw_face(layer, fish, shape);
}

typedef struct {
    const tank_profile_t *profile;
    const lv_area_t *viewport; // NULL uses the aquarium camera.
    float phase;
} tank_scene_t;

static view_plane_t scenery_plane(const tank_scene_t *scene, float depth)
{
    if (!scene->viewport) return view_plane(depth);
    const lv_area_t *area = scene->viewport;
    const float cx = (APP_SCREEN_W - 1) * 0.5f;
    const float cy = (APP_SCREEN_H - 1) * 0.5f;
    const float near = 0.5f - depth;
    return (view_plane_t){
        .scale_x = (area->x2 - area->x1) / (2.0f * cx) * (1.0f + near * 0.07f),
        .scale_y = (area->y2 - area->y1) / (2.0f * cy),
        .shift_x = (area->x1 + area->x2) * 0.5f - cx,
        .shift_y = (area->y1 + area->y2) * 0.5f - cy,
    };
}

static void tank_triangle(lv_layer_t *layer, view_plane_t plane, int x1, int y1,
                          int x2, int y2, int x3, int y3, uint32_t color)
{
    lv_point_t a = project(plane, x1, y1);
    lv_point_t b = project(plane, x2, y2);
    lv_point_t c = project(plane, x3, y3);
    triangle(layer, a.x, a.y, b.x, b.y, c.x, c.y, color);
}

static void draw_blade(lv_layer_t *layer, const tank_scene_t *scene, int root, int length, int lean, float phase,
                       uint32_t shade, uint32_t light)
{
    view_plane_t plane = scenery_plane(scene, RIBBON_DEPTH);
    int last_x = root;
    int last_y = scene->profile->floor_y + 8;
    bool slim = scene->profile->slim_ribbons;
    int last_width = slim ? 2 : 3;
    for (int segment = 1; segment <= 8; segment++) {
        float height = segment / 8.0f;
        int x = root + (int)(height * (lean + 13 * sinf(phase + height * 4)));
        int y = scene->profile->floor_y + 8 - (int)(height * length);
        float width_scale = slim ? 3 + 2 * sinf(height * 3.14f) : 4 + 10 * sinf(height * 3.14f);
        int width = (int)((1.0f - height) * width_scale);
        tank_triangle(layer, plane, last_x - last_width, last_y, last_x, last_y, x, y, shade);
        tank_triangle(layer, plane, last_x - last_width, last_y, x, y, x - width, y, shade);
        tank_triangle(layer, plane, last_x, last_y, last_x + last_width, last_y, x + width, y, light);
        tank_triangle(layer, plane, last_x, last_y, x + width, y, x, y, light);
        last_x = x;
        last_y = y;
        last_width = width;
    }
}

static void draw_plants(lv_layer_t *layer, const tank_scene_t *scene)
{
    const tank_profile_t *tank = scene->profile;
    int root_offset = tank->slim_ribbons ? 3 : 0;
    for (size_t i = 0; i < tank->ribbon_count; i++) {
        const tank_ribbon_t *ribbon = &tank->ribbons[i];
        float phase = scene->phase * 0.8f + i * 0.8f;
        draw_blade(layer, scene, ribbon->x - root_offset, ribbon->height * 3 / 4, -ribbon->lean,
                   phase + 0.7f, tank->secondary_shade, tank->secondary_light);
        draw_blade(layer, scene, ribbon->x + root_offset, ribbon->height, ribbon->lean,
                   phase, tank->ribbon_shade, tank->ribbon_light);
    }
}

static void tank_line(lv_layer_t *layer, view_plane_t plane, int x1, int y1, int x2, int y2, int width,
                      uint32_t color)
{
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    lv_point_t a = project(plane, x1, y1);
    lv_point_t b = project(plane, x2, y2);
    line.p1 = (lv_point_precise_t){a.x, a.y};
    line.p2 = (lv_point_precise_t){b.x, b.y};
    line.color = lv_color_hex(color);
    line.width = LV_MAX(1, (int)lroundf(width * plane.scale_y));
    line.round_start = true;
    line.round_end = true;
    lv_draw_line(layer, &line);
}

static void draw_stem(lv_layer_t *layer, const tank_scene_t *scene, const tank_stem_t *stem)
{
    view_plane_t plane = scenery_plane(scene, STEM_DEPTH);
    int root = stem->x;
    float phase = scene->phase * 0.65f + stem->phase;
    int x = root, y = scene->profile->floor_y + 5;
    for (int node = 1; node <= 8; node++) {
        int next_x = root + (int)(node * 2 * sinf(phase + node * 0.28f));
        int next_y = scene->profile->floor_y + 5 - node * stem->height / 8;
        int leaf = 22 - node * 2;
        int side = node % 2 ? -1 : 1;
        tank_line(layer, plane, x, y, next_x, next_y, 2, scene->profile->stalk_color);
        tank_triangle(layer, plane, next_x, next_y + 5, next_x + side * leaf, next_y - 12,
                 next_x + side * (leaf / 3), next_y - 8, scene->profile->leaf_light);
        tank_triangle(layer, plane, next_x, next_y + 5, next_x - side * (leaf - 3), next_y - 6,
                 next_x - side * (leaf / 3), next_y - 7, scene->profile->leaf_shade);
        x = next_x;
        y = next_y;
    }
}

static void draw_coral(lv_layer_t *layer, const tank_profile_t *tank, view_plane_t plane,
                       int x, int y, int direction)
{
    const uint32_t base = tank->coral_base, tip = tank->coral_tip;
    tank_line(layer, plane, x, y, x + 10 * direction, y - 39, 7, base);
    tank_line(layer, plane, x + 10 * direction, y - 39, x + 12 * direction, y - 64, 5, tip);
    for (int branch = 0; branch < 4; branch++) {
        int sign = branch % 2 ? direction : -direction;
        int joint_x = x + branch * 3 * direction;
        int joint_y = y - 14 - branch * 9;
        int end_x = joint_x + sign * (26 - branch * 3);
        int end_y = joint_y - 16;
        tank_line(layer, plane, joint_x, joint_y, end_x, end_y, 5, base);
        tank_line(layer, plane, end_x, end_y, end_x + sign * 5, end_y - 13, 3, tip);
        tank_line(layer, plane, (joint_x + end_x) / 2, (joint_y + end_y) / 2,
                  end_x - sign * 10, end_y - 11, 3, tip);
    }
}

static void draw_rock(lv_layer_t *layer, const tank_profile_t *tank, view_plane_t plane,
                      int x, int y, int w, int h)
{
    tank_triangle(layer, plane, x, y, x + w / 4, y - h, x + w, y, tank->rock_colors[0]);
    tank_triangle(layer, plane, x + w / 4, y - h, x + w * 3 / 4, y - h * 4 / 5,
             x + w, y, tank->rock_colors[1]);
    tank_triangle(layer, plane, x, y, x + w * 2 / 3, y - h / 3, x + w, y, tank->rock_colors[2]);
    tank_triangle(layer, plane, x + w / 4, y - h, x + w / 2, y - h * 4 / 5,
             x + w / 7, y - h / 3, tank->rock_colors[3]);
}

static void draw_floor(lv_layer_t *layer, const tank_scene_t *scene)
{
    const tank_profile_t *tank = scene->profile;
    int floor_top = project(scenery_plane(scene, 0.86f), 0, tank->floor_y).y;
    if (layer->_clip_area.y2 < floor_top) return;
    int left = scene->viewport ? scene->viewport->x1 : 0;
    int right = scene->viewport ? scene->viewport->x2 : APP_SCREEN_W - 1;
    int bottom = scene->viewport ? scene->viewport->y2 : APP_SCREEN_H - 1;
    rounded_rect(layer, left, floor_top, right - left + 1, bottom - floor_top + 1, tank->floor_color, 0);
    if (tank->pebble_count == 0) return;
    for (int row = 0; tank->floor_y + row * 9 < APP_SCREEN_H + 13; row++) {
        float depth = fmaxf(0.12f, 0.86f - row * 0.13f);
        view_plane_t plane = scenery_plane(scene, depth);
        for (int column = -3; column < 40; column++) {
            unsigned variation = (unsigned)(column * 1193 + row * 997);
            int x = column * 29 - (row % 2) * 13 + (int)(variation % 9);
            int y = tank->floor_y + row * 9 + (int)(variation % 5);
            lv_point_t at = project(plane, x, y);
            int width = (int)((11 + variation % 13) * plane.scale_x);
            int height = (int)((5 + variation % 5) * plane.scale_y);
            if (at.x > layer->_clip_area.x2 || at.x + width < layer->_clip_area.x1 ||
                at.y > layer->_clip_area.y2 || at.y + height + 2 < layer->_clip_area.y1) continue;
            int shadow_offset = scene->viewport ? 1 : 2;
            rounded_rect(layer, at.x, at.y + shadow_offset, width, height, tank->pebble_shadow, LV_RADIUS_CIRCLE);
            rounded_rect(layer, at.x, at.y, width, height,
                         tank->pebble_colors[(variation / 7) % tank->pebble_count], LV_RADIUS_CIRCLE);
        }
    }
}

static void draw_depth_band(lv_layer_t *layer, const tank_scene_t *scene, int band)
{
    const tank_profile_t *tank = scene->profile;
    if (band == depth_band(STEM_DEPTH)) {
        for (size_t i = 0; i < tank->stem_count; i++) {
            draw_stem(layer, scene, &tank->stems[i]);
        }
    }
    if (band == depth_band(RIBBON_DEPTH)) draw_plants(layer, scene);
    for (size_t i = 0; i < tank->coral_count; i++) {
        const tank_coral_t *coral = &tank->corals[i];
        float depth = decoration_depth(coral->floor_offset);
        if (band == depth_band(depth)) {
            draw_coral(layer, tank, scenery_plane(scene, depth), coral->x, tank->floor_y + coral->floor_offset,
                       coral->direction);
        }
    }
    for (size_t i = 0; i < tank->rock_count; i++) {
        const tank_rock_t *rock = &tank->rocks[i];
        float depth = decoration_depth(rock->floor_offset);
        if (band == depth_band(depth)) {
            draw_rock(layer, tank, scenery_plane(scene, depth), rock->x, tank->floor_y + rock->floor_offset,
                      rock->width, rock->height);
        }
    }
}

static void draw_pellets(lv_layer_t *layer)
{
    view_plane_t plane = view_plane(FOOD_DEPTH);
    for (int i = 0; i < PELLET_COUNT; i++) {
        const pellet_t *pellet = &s_pellets[i];
        if (!pellet->frames_left) continue;
        lv_point_t at = project(plane, pellet->x, pellet->y);
        rounded_rect(layer, at.x - 4, at.y - 4, 8, 8, 0xEFB862, LV_RADIUS_CIRCLE);
        rounded_rect(layer, at.x - 2, at.y - 3, 3, 3, 0xFFE1A2, LV_RADIUS_CIRCLE);
    }
}

static void draw_tank(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    unsigned order[AQUARIUM_MAX_FISH];
    for (unsigned i = 0; i < s_fish_count; i++) {
        unsigned at = i;
        while (at > 0 && s_fish[order[at - 1]].depth < s_fish[i].depth) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = i;
    }
    tank_scene_t scene = {.profile = s_tank_profile, .phase = s_phase};
    draw_floor(layer, &scene);
    for (int band = DEPTH_BANDS - 1; band >= 0; band--) {
        draw_depth_band(layer, &scene, band);
        for (unsigned i = 0; i < s_fish_count; i++) {
            const fish_t *fish = &s_fish[order[i]];
            if (depth_band(fish->depth) == band) draw_fish(layer, fish);
        }
        if (band == depth_band(FOOD_DEPTH)) draw_pellets(layer);
    }
    if (s_ripple_age > 0) {
        lv_draw_rect_dsc_t ripple;
        lv_draw_rect_dsc_init(&ripple);
        ripple.bg_opa = LV_OPA_TRANSP;
        ripple.border_color = lv_color_hex(0x91D9DD);
        ripple.border_width = 2;
        ripple.border_opa = (lv_opa_t)(s_ripple_age * 13);
        ripple.radius = LV_RADIUS_CIRCLE;
        int radius = 9 + 2 * (16 - s_ripple_age);
        lv_area_t area = {s_ripple.x - radius, s_ripple.y - radius,
                          s_ripple.x + radius, s_ripple.y + radius};
        lv_draw_rect(layer, &ripple, &area);
    }
}

void aquarium_draw_tank_preview(lv_layer_t *layer, const lv_area_t *bounds)
{
    const tank_profile_t *tank = s_tank_profile;
    lv_area_t water = {bounds->x1 + 23, bounds->y1 + 40, bounds->x2 - 23, bounds->y2 - 24};
    rounded_rect(layer, bounds->x1, bounds->y1, lv_area_get_width(bounds),
                 lv_area_get_height(bounds), 0x11191D, 0);
    int width = lv_area_get_width(&water);
    int height = lv_area_get_height(&water);
    int surface_left = water.x1 + 22, surface_right = water.x2 - 22;
    int rear_y = water.y1 - 21;
    lv_color_t top = lv_color_hex(tank->background_top);
    lv_color_t bottom = lv_color_hex(tank->background_bottom);
    lv_color_t surface = lv_color_mix(lv_color_hex(0xC5F4EB), top, LV_OPA_30);
    uint32_t far_surface = lv_color_to_u32(lv_color_mix(top, surface, LV_OPA_60));
    triangle(layer, surface_left, rear_y, surface_right, rear_y, water.x2, water.y1, far_surface);
    triangle(layer, surface_left, rear_y, water.x2, water.y1, water.x1, water.y1, far_surface);

    lv_area_t previous_clip = layer->_clip_area;
    lv_area_t water_clip = {
        LV_MAX(previous_clip.x1, water.x1), LV_MAX(previous_clip.y1, water.y1),
        LV_MIN(previous_clip.x2, water.x2), LV_MIN(previous_clip.y2, water.y2),
    };
    if (water_clip.x1 <= water_clip.x2 && water_clip.y1 <= water_clip.y2) {
        layer->_clip_area = water_clip;
        lv_draw_rect_dsc_t gradient;
        lv_draw_rect_dsc_init(&gradient);
        gradient.bg_grad.dir = LV_GRAD_DIR_VER;
        gradient.bg_grad.stops_count = 2;
        gradient.bg_grad.stops[0] = (lv_grad_stop_t){surface, LV_OPA_COVER, 0};
        gradient.bg_grad.stops[1] = (lv_grad_stop_t){bottom, LV_OPA_COVER, 255};
        lv_draw_rect(layer, &gradient, &water);

        lv_draw_triangle_dsc_t ray;
        lv_draw_triangle_dsc_init(&ray);
        ray.color = lv_color_hex(0xD2FCF0);
        ray.opa = LV_OPA_10;
        for (int i = 1; i <= 3; i++) {
            int x = water.x1 + width * i / 4;
            ray.p[0] = (lv_point_precise_t){x, water.y1};
            ray.p[1] = (lv_point_precise_t){x + width / 18, water.y1};
            ray.p[2] = (lv_point_precise_t){x + width / 13, water.y1 + height * (9 - i) / 10};
            lv_draw_triangle(layer, &ray);
        }
        tank_scene_t scene = {.profile = tank, .viewport = &water, .phase = 1.2f};
        draw_floor(layer, &scene);
        for (int band = DEPTH_BANDS - 1; band >= 0; band--) draw_depth_band(layer, &scene, band);
        layer->_clip_area = previous_clip;
    }

    rounded_rect(layer, water.x1 - 4, water.y2 + 1, width + 8, 11, 0x27383D, 0);
    rounded_rect(layer, surface_left, rear_y, surface_right - surface_left + 1, 1, 0x629393, 0);
    rounded_rect(layer, water.x1, water.y1, width, 2, 0xA7D6D0, 0);
    rounded_rect(layer, water.x1, water.y1, 2, height, 0x6F9F9E, 0);
    rounded_rect(layer, water.x2 - 1, water.y1, 2, height, 0x497777, 0);
}

static void invalidate(int x, int y, int half_width, int half_height)
{
    lv_area_t area = {x - half_width, y - half_height, x + half_width, y + half_height};
    lv_obj_invalidate_area(s_tank, &area);
}

static size_t default_fish_species(unsigned slot)
{
    if (slot < AQUARIUM_RESIDENT_COUNT) return fish_roster[slot].species;
    size_t available = fish_catalog_count - FISH_BUILTIN_SPECIES_COUNT;
    if (!available) return fish_roster[0].species;
    return FISH_BUILTIN_SPECIES_COUNT + (slot - AQUARIUM_RESIDENT_COUNT) % available;
}

static uint32_t species_color(const char *id)
{
    uint32_t hash = UINT32_C(2166136261);
    for (const unsigned char *p = (const unsigned char *)id; *p; ++p)
        hash = (hash ^ *p) * UINT32_C(16777619);
    uint32_t red = 64 + (hash & 0x9f);
    uint32_t green = 64 + ((hash >> 8) & 0x9f);
    uint32_t blue = 64 + ((hash >> 16) & 0x9f);
    return red << 16 | green << 8 | blue;
}

static bool write_growth(time_t now);

static uint32_t adjust_color(uint32_t color, int delta)
{
    int red = LV_CLAMP(0, (int)((color >> 16) & 0xff) + delta, 255);
    int green = LV_CLAMP(0, (int)((color >> 8) & 0xff) + delta, 255);
    int blue = LV_CLAMP(0, (int)(color & 0xff) + delta, 255);
    return (uint32_t)red << 16 | (uint32_t)green << 8 | (uint32_t)blue;
}

static const fish_resident_t *resident_for_species(size_t species)
{
    for (unsigned i = 0; i < AQUARIUM_RESIDENT_COUNT; i++) {
        if (fish_roster[i].species == species) return &fish_roster[i];
    }
    return NULL;
}

fish_palette_t aquarium_fish_palette(size_t species)
{
    const fish_profile_t *profile = &fish_catalog[species];
    if (profile->has_palette) return profile->palette;

    const fish_resident_t *resident = resident_for_species(species);
    if (resident) return (fish_palette_t){resident->body, resident->fin, resident->marking};

    uint32_t body = species_color(profile->id);
    return (fish_palette_t){body, adjust_color(body, -35), adjust_color(body, 45)};
}

static fish_t make_fish(unsigned slot, size_t species)
{
    const fish_resident_t *resident = slot < AQUARIUM_RESIDENT_COUNT ? &fish_roster[slot] : NULL;
    const fish_profile_t *profile = &fish_catalog[species];
    bool use_default = resident && species == resident->species;
    const fish_resident_t *species_resident = use_default ? resident : resident_for_species(species);
    int x = resident ? resident->x : 100 + (int)((slot - AQUARIUM_RESIDENT_COUNT) % 4) * 270;
    int y = resident ? resident->y : 150 + (int)((slot - AQUARIUM_RESIDENT_COUNT) / 4) * 180;
    int direction = resident ? resident->direction : (slot % 2 ? -1 : 1);
    int size = species_resident ? species_resident->starting_size
        : (profile->min_size + profile->max_size) / 2;
    float phase = resident ? resident->phase : (float)slot * 1.17f;
    float cruise = profile->cruise_speed * (FRAME_MS / 1000.0f);
    return (fish_t){
        .x = x, .y = y, .vx = direction * cruise,
        .depth = 0.15f + (slot % 4) * 0.20f,
        .phase = phase, .stroke_phase = phase, .stroke_power = 0.55f,
        .size = size, .palette = aquarium_fish_palette(species),
        .direction = direction, .cruising_depth = y, .home_x = x,
        .pitch_cos = 1.0f, .species = species,
        .name = use_default ? resident->name : profile->common_name,
    };
}

static void apply_saved_name(unsigned slot)
{
    if (s_saved.names[slot][0]) s_fish[slot].name = s_saved.names[slot];
}

static size_t find_species(const char *id)
{
    for (size_t i = 0; i < fish_catalog_count; i++) {
        if (strcmp(id, fish_catalog[i].id) == 0) return i;
    }
    return SIZE_MAX;
}

static void load_growth(void)
{
    bool loaded = false;
    bool migrated = false;
    nvs_handle_t storage;
    if (nvs_open("aquarium", NVS_READONLY, &storage) == ESP_OK) {
        size_t length = sizeof(s_saved);
        loaded = nvs_get_blob(storage, "growth_v4", &s_saved, &length) == ESP_OK &&
                 length == sizeof(s_saved);
        if (!loaded) {
            memset(&s_saved, 0, sizeof(s_saved));
            length = sizeof(s_saved.roster);
            loaded = nvs_get_blob(storage, "growth_v3", &s_saved.roster, &length) == ESP_OK &&
                     length == sizeof(s_saved.roster);
            if (!loaded) memset(&s_saved.roster, 0, sizeof(s_saved.roster));
        }
        if (!loaded) {
            aquarium_snapshot_v2_t previous = {0};
            length = sizeof(previous);
            if (nvs_get_blob(storage, "growth_v2", &previous, &length) == ESP_OK &&
                length == sizeof(previous)) {
                s_saved.roster.growth.saved_at = previous.growth.saved_at;
                s_saved.roster.growth.feeding_day = previous.growth.feeding_day;
                memcpy(s_saved.roster.growth.fish, previous.growth.fish, sizeof(previous.growth.fish));
                memcpy(s_saved.roster.species_id, previous.species_id, sizeof(previous.species_id));
                s_saved.roster.fish_count = AQUARIUM_DEFAULT_FISH_COUNT;
                loaded = migrated = true;
            }
        }
        if (!loaded) {
            growth_snapshot_v2_t previous = {0};
            length = sizeof(previous);
            if (nvs_get_blob(storage, "growth_v1", &previous, &length) == ESP_OK &&
                length == sizeof(previous)) {
                s_saved.roster.growth.saved_at = previous.saved_at;
                s_saved.roster.growth.feeding_day = previous.feeding_day;
                memcpy(s_saved.roster.growth.fish, previous.fish, sizeof(previous.fish));
                s_saved.roster.fish_count = AQUARIUM_DEFAULT_FISH_COUNT;
                loaded = migrated = true;
            }
        }
        nvs_close(storage);
    }

    if (s_saved.roster.fish_count < 1 || s_saved.roster.fish_count > AQUARIUM_MAX_FISH)
        s_saved.roster.fish_count = AQUARIUM_DEFAULT_FISH_COUNT;
    s_fish_count = s_saved.roster.fish_count;

    for (unsigned i = 0; i < AQUARIUM_MAX_FISH; i++) {
        char *id = s_saved.roster.species_id[i];
        id[SPECIES_ID_CAPACITY - 1] = '\0';
        size_t fallback = default_fish_species(i);
        size_t species = *id ? find_species(id) : fallback;
        bool valid = species != SIZE_MAX;
        if (!valid) {
            species = fallback;
            *id = '\0';
        }
        s_fish[i] = make_fish(i, species);
        s_saved.names[i][AQUARIUM_NAME_CAPACITY - 1] = '\0';
        apply_saved_name(i);
        growth_state_t *state = &s_saved.roster.growth.fish[i];
        const fish_profile_t *profile = &fish_catalog[species];
        if (!loaded || (migrated && i >= AQUARIUM_RESIDENT_COUNT) ||
            !valid || !isfinite(state->size)) {
            *state = (growth_state_t){.size = s_fish[i].size};
        }
        state->size = LV_CLAMP(profile->min_size, state->size, profile->max_size);
        state->pellets_today = LV_MIN(state->pellets_today, profile->daily_limit);
        s_fish[i].size = (int)lroundf(state->size);
        if (i >= AQUARIUM_RESIDENT_COUNT && !*id)
            strlcpy(id, fish_catalog[species].id, SPECIES_ID_CAPACITY);
    }
    s_loaded_at_ms = s_growth_at_ms = s_offline_day_at_ms = app_uptime_ms();
    if (migrated) (void)write_growth(time(NULL));
}

static bool write_snapshot(const aquarium_snapshot_t *snapshot)
{
    nvs_handle_t storage;
    esp_err_t result = nvs_open("aquarium", NVS_READWRITE, &storage);
    if (result == ESP_OK) {
        result = nvs_set_blob(storage, "growth_v4", snapshot, sizeof(*snapshot));
        if (result == ESP_OK) result = nvs_commit(storage);
        nvs_close(storage);
    }
    if (result != ESP_OK) ESP_LOGW("aquarium", "Growth save failed: %s", esp_err_to_name(result));
    return result == ESP_OK;
}

static bool write_growth(time_t now)
{
    aquarium_snapshot_t snapshot = s_saved;
    snapshot.roster.growth.saved_at = now >= APP_VALID_TIME_THRESHOLD ? now : 0;
    return write_snapshot(&snapshot);
}

static void refresh_growth(uint64_t uptime_ms, time_t now)
{
    if (uptime_ms - s_growth_at_ms < 1000) return;
    float hours = (uptime_ms - s_growth_at_ms) / HOUR_MS;
    s_growth_at_ms = uptime_ms;
    bool new_day = false;
    if (now >= APP_VALID_TIME_THRESHOLD) {
        uint32_t day = (now + clock_prefs_utc_offset_seconds()) / DAY_SECONDS;
        if (day > s_saved.roster.growth.feeding_day) {
            new_day = s_saved.roster.growth.feeding_day != 0;
            s_saved.roster.growth.feeding_day = day;
            s_growth_dirty = true;
        }
        if (s_saved.roster.growth.saved_at > 0) {
            /* The uptime since loading is already included in live shrinkage. */
            double offline_seconds = difftime(now, s_saved.roster.growth.saved_at) -
                                     (uptime_ms - s_loaded_at_ms) / 1000.0;
            hours += (float)(fmax(0.0, offline_seconds) / 3600.0);
            s_saved.roster.growth.saved_at = 0;
        }
    } else if (uptime_ms - s_offline_day_at_ms >= DAY_SECONDS * UINT64_C(1000)) {
        new_day = true;
        s_offline_day_at_ms = uptime_ms;
    }

    for (unsigned i = 0; i < AQUARIUM_MAX_FISH; i++) {
        growth_state_t *state = &s_saved.roster.growth.fish[i];
        const fish_profile_t *profile = &fish_catalog[s_fish[i].species];
        if (new_day) state->pellets_today = 0;
        state->size = fmaxf(profile->min_size, state->size - hours * profile->shrink_per_hour);
        s_fish[i].size = (int)lroundf(state->size);
    }
    s_growth_dirty |= new_day;
}

size_t aquarium_fish_count(void)
{
    return s_fish_count;
}

aquarium_fish_entry_t aquarium_get_fish(unsigned slot)
{
    aquarium_fish_entry_t entry = {.original_slot = -1};
    if (slot < s_fish_count) {
        entry.species = s_fish[slot].species;
        entry.original_slot = (int)slot;
        strlcpy(entry.name, s_fish[slot].name, sizeof(entry.name));
    }
    return entry;
}

bool aquarium_save_roster(const aquarium_fish_entry_t *entries, size_t count)
{
    if (count < 1 || count > AQUARIUM_MAX_FISH) return false;
    bool changed = count != s_fish_count;
    for (unsigned i = 0; i < count; i++) {
        const aquarium_fish_entry_t *entry = &entries[i];
        if (entry->species >= fish_catalog_count || !entry->name[0] ||
            !memchr(entry->name, '\0', sizeof(entry->name)) ||
            strlen(fish_catalog[entry->species].id) >= SPECIES_ID_CAPACITY) return false;
        int previous = entry->original_slot;
        if (previous < -1 || previous >= (int)s_fish_count ||
            (previous >= 0 && s_fish[previous].species != entry->species)) return false;
        changed |= previous != (int)i || strcmp(entry->name, s_fish[i].name) != 0;
    }
    if (!changed) return true;

    time_t now = time(NULL);
    refresh_growth(app_uptime_ms(), now);
    aquarium_snapshot_t snapshot = s_saved;
    fish_t fish[AQUARIUM_MAX_FISH];
    snapshot.roster.fish_count = (uint8_t)count;
    snapshot.roster.growth.saved_at = now >= APP_VALID_TIME_THRESHOLD ? now : 0;
    for (unsigned i = 0; i < count; i++) {
        const aquarium_fish_entry_t *entry = &entries[i];
        int previous = entry->original_slot;
        if (previous >= 0) {
            fish[i] = s_fish[previous];
            snapshot.roster.growth.fish[i] = s_saved.roster.growth.fish[previous];
        } else {
            fish[i] = make_fish(i, entry->species);
            snapshot.roster.growth.fish[i] = (growth_state_t){.size = fish[i].size};
        }
        strlcpy(snapshot.roster.species_id[i], fish_catalog[entry->species].id,
                sizeof(snapshot.roster.species_id[i]));
        strlcpy(snapshot.names[i], entry->name, sizeof(snapshot.names[i]));
    }
    if (!write_snapshot(&snapshot)) return false;

    s_saved = snapshot;
    memcpy(s_fish, fish, count * sizeof(*fish));
    for (unsigned i = 0; i < count; i++) apply_saved_name(i);
    s_fish_count = (unsigned)count;
    s_growth_dirty = false;
    lv_obj_invalidate(s_tank);
    return true;
}

bool aquarium_make_all_fish_hungry(void)
{
    uint8_t previous[AQUARIUM_MAX_FISH];
    bool changed = false;
    for (unsigned i = 0; i < AQUARIUM_MAX_FISH; i++) {
        previous[i] = s_saved.roster.growth.fish[i].pellets_today;
        changed |= previous[i] != 0;
        s_saved.roster.growth.fish[i].pellets_today = 0;
    }
    if (!changed) return true;

    if (!write_growth(time(NULL))) {
        for (unsigned i = 0; i < AQUARIUM_MAX_FISH; i++)
            s_saved.roster.growth.fish[i].pellets_today = previous[i];
        return false;
    }
    s_growth_dirty = false;
    return true;
}

static float predict_yield(unsigned index)
{
    const fish_t *fish = &s_fish[index];
    float lift = 0;
    for (unsigned i = 0; i < s_fish_count; i++) {
        if (i == index) continue;
        const fish_t *other = &s_fish[i];
        float dx = other->x - fish->x;
        float closing_x = other->vx - fish->vx;
        if (dx * closing_x >= 0) continue;
        float lead = LV_CLAMP(0.0f, -dx / closing_x, 12.0f);
        float dx_ahead = dx + closing_x * lead;
        float dy = fish->y - other->y;
        float dy_ahead = dy + (fish->vy - other->vy) * lead;
        float range = fish->size + other->size;
        if (fabsf(dx_ahead) > range * 1.8f) continue;
        float overlap = fmaxf(0, 1.0f - fabsf(dy_ahead) / range);
        float direction = fabsf(dy) > 1 ? copysignf(1, dy) : (index < i ? -1.0f : 1.0f);
        lift += direction * overlap * 0.55f;
    }
    return LV_CLAMP(-0.7f, lift, 0.7f);
}

static void swim(unsigned index, float yield)
{
    fish_t *fish = &s_fish[index];
    const fish_profile_t *profile = &fish_catalog[fish->species];
    growth_state_t *state = &s_saved.roster.growth.fish[index];
    float cruise_step = profile->cruise_speed * (FRAME_MS / 1000.0f);
    float chase_step = profile->chase_speed * (FRAME_MS / 1000.0f);
    const fish_swim_profile_t *motion = &profile->motion;
    float pulse = 1.0f + motion->pulse * sinf(fish->stroke_phase);
    float target_vx = fish->direction * cruise_step * pulse;
    float depth = fish->cruising_depth + motion->depth_range * sinf(s_phase * 0.7f + fish->phase);
    float target_vy = LV_CLAMP(-1.8f, (depth - fish->y) * 0.035f, 1.8f);
    if (fish->bite_frames > 0) fish->bite_frames--;
    float nearest = INFINITY;
    int target_facing = fish->direction;
    float food_vx = 0, food_vy = 0, food_pitch = 0;

    bool crossing = fish->wall_route == WALL_EXIT || fish->wall_route == WALL_ENTER;
    for (int i = 0; !crossing && i < PELLET_COUNT && state->pellets_today < profile->daily_limit; i++) {
        pellet_t *pellet = &s_pellets[i];
        if (!pellet->frames_left) continue;
        float dx = pellet->x - fish->x;
        float dy = pellet->y - fish->y;
        int facing = fabsf(dx) < fish->size * 0.5f ? fish->direction : (dx < 0 ? -1 : 1);
        bool near_vertical_edge = pellet->y > s_tank_profile->floor_y || pellet->y < 36;
        float bite_height = near_vertical_edge ? fish->size * 0.75f + 8 : 13;
        float mouth_x = fish->direction * fish->pitch_cos * fish->size;
        float mouth_y = fish->pitch_sin * fish->size;
        if (fabsf(dx - mouth_x) < 14 && fabsf(dy - mouth_y) < bite_height &&
            fabsf(fish->depth - FOOD_DEPTH) < 0.065f) {
            pellet->frames_left = 0;
            fish->bite_frames = 4;
            state->pellets_today++;
            state->size = fminf(profile->max_size, state->size + profile->growth_per_pellet);
            fish->size = (int)lroundf(state->size);
            s_growth_dirty = true;
            continue;
        }
        float distance = dx * dx + dy * dy;
        if (distance >= nearest) continue;
        nearest = distance;
        target_facing = facing;
        food_pitch = LV_CLAMP(-MAX_SWIM_PITCH, atan2f(dy, fabsf(dx)), MAX_SWIM_PITCH);
        float approach_x = dx - facing * cosf(food_pitch) * fish->size;
        float approach_y = dy - sinf(food_pitch) * fish->size;
        float distance_to_bite = hypotf(approach_x, approach_y);
        float speed = fminf(chase_step, distance_to_bite * 0.22f);
        float scale = speed / fmaxf(distance_to_bite, 1.0f);
        food_vx = approach_x * scale;
        food_vy = approach_y * scale;
    }

    bool chasing = state->pellets_today < profile->daily_limit && isfinite(nearest);
    float cruise_depth = 0.23f + (index % 4) * 0.18f +
                         0.05f * sinf(s_phase * 0.6f + fish->phase);
    float target_depth = chasing ? FOOD_DEPTH : cruise_depth;
    fish->depth += (target_depth - fish->depth) * (chasing ? 0.22f : 0.045f);
    if (chasing) {
        fish->wall_route = WALL_NONE;
        target_vx = food_vx;
        target_vy = food_vy;
    } else {
        int side_margin = LV_MAX(64, fish->size * 3 / 2 + 12);
        int left = side_margin, right = APP_SCREEN_W - side_margin;
        if (motion->home_radius > 0) {
            int home = fish->home_x;
            left = LV_MAX(left, home - motion->home_radius);
            right = LV_MIN(right, home + motion->home_radius);
            if (fish->x < left) target_vx = fmaxf(target_vx, cruise_step);
            if (fish->x > right) target_vx = fminf(target_vx, -cruise_step);
        } else {
            if (fish->wall_route == WALL_TURN && fish->x >= left && fish->x <= right)
                fish->wall_route = WALL_NONE;
            if (fish->wall_route == WALL_NONE &&
                ((fish->x < left && fish->direction < 0) ||
                 (fish->x > right && fish->direction > 0))) {
                bool pass = esp_random() % 3 != 0;
                fish->wall_route = pass ? WALL_EXIT : WALL_TURN;
                fish->wall_direction = pass ? fish->direction : -fish->direction;
            }
            if (fish->wall_route != WALL_NONE) target_vx = fish->wall_direction * cruise_step * pulse;
        }
    }
    target_vy += yield * (chasing ? 0.20f : 1.0f);
    if (chasing) {
        float approach_speed = hypotf(target_vx, target_vy);
        if (approach_speed > chase_step) {
            target_vx *= chase_step / approach_speed;
            target_vy *= chase_step / approach_speed;
        }
    }

    float before = hypotf(fish->vx, fish->vy);
    fish->vx += (target_vx - fish->vx) * 0.18f;
    fish->vy += (target_vy - fish->vy) * 0.18f;
    float speed = hypotf(fish->vx, fish->vy);
    float effort = LV_CLAMP(0.25f, speed / fmaxf(cruise_step, 0.01f), 2.0f);
    float power = LV_CLAMP(0.25f, 0.24f + 0.29f * effort + fmaxf(0, speed - before), 1.0f);
    fish->stroke_power += (power - fish->stroke_power) * 0.16f;
    fish->stroke_phase += TAU * motion->stroke_hz * (0.65f + 0.35f * effort) * (FRAME_MS / 1000.0f);
    if (fish->stroke_phase >= TAU) fish->stroke_phase -= TAU;
    if (chasing) {
        fish->direction = target_facing;
    } else if (fabsf(fish->vx) > 0.35f) {
        fish->direction = fish->vx < 0 ? -1 : 1;
    }
    float desired_pitch = chasing ? food_pitch : atan2f(fish->vy, fmaxf(fabsf(fish->vx), 2.0f));
    fish->pitch += (desired_pitch - fish->pitch) * 0.20f;
    fish->pitch_sin = sinf(fish->pitch);
    fish->pitch_cos = cosf(fish->pitch);
    fish->x += fish->vx;
    fish->y += fish->vy;
}

static void keep_in_tank(fish_t *fish)
{
    int vertical_margin = fish->size * 3 / 4 + 2;
    if (fish->wall_route != WALL_EXIT && fish->wall_route != WALL_ENTER)
        fish->x = LV_CLAMP(fish->size, fish->x, APP_SCREEN_W - 1 - fish->size);
    fish->y = LV_CLAMP(vertical_margin, fish->y, APP_SCREEN_H - 1 - vertical_margin);
}

static void fish_extents(const fish_t *fish, float *width, float *height)
{
    const fish_profile_t *profile = &fish_catalog[fish->species];
    const fish_shape_t *shape = profile->shape;
    float length = fmaxf(fish->size * 1.67f + 5.5f,
                         fish->size * shape->half_width / 100.0f +
                         shape->tail_extension_hundredths / 100.0f + 1.5f);
    const fish_swim_profile_t *motion = &profile->motion;
    float shape_height = shape->half_height * profile->art_height_percent / 100.0f;
    float depth = fmaxf(fish->size * 0.75f + 1.5f, fish->size * shape_height / 100.0f + 1.5f) +
                  fish->size * (motion->body_wave + motion->fin_flutter) / 100.0f;
    float slope = fabsf(fish->pitch_sin);
    *width = length * fish->pitch_cos + depth * slope;
    *height = depth * fish->pitch_cos + length * slope;
}

static void advance_wall_crossing(fish_t *fish)
{
    if (fish->wall_route != WALL_EXIT && fish->wall_route != WALL_ENTER) return;

    view_plane_t plane = view_plane(fish->depth);
    float left, unused_y;
    unproject(plane, (lv_point_t){0, 0}, &left, &unused_y);
    float right = left + APP_SCREEN_W / plane.scale_x;
    float half_width, half_height;
    fish_extents(fish, &half_width, &half_height);
    half_width += 2.0f / plane.scale_x;

    // Move only after the whole sprite has left the visible side.
    if (fish->wall_route == WALL_EXIT) {
        if (fish->wall_direction > 0 && fish->x - half_width >= right) {
            fish->x -= right - left + 2 * half_width;
            fish->wall_route = WALL_ENTER;
        } else if (fish->wall_direction < 0 && fish->x + half_width <= left) {
            fish->x += right - left + 2 * half_width;
            fish->wall_route = WALL_ENTER;
        }
    } else if (fish->x - half_width >= left && fish->x + half_width <= right) {
        fish->wall_route = WALL_NONE;
    }
}

static void separate_fish(void)
{
    /* Resolve intersecting sprite envelopes, including each tail's sweep. */
    for (int pass = 0; pass < 8; pass++) {
        for (unsigned i = 0; i < s_fish_count; i++) {
            fish_t *a = &s_fish[i];
            for (unsigned j = i + 1; j < s_fish_count; j++) {
                fish_t *b = &s_fish[j];
                float dx = b->x - a->x;
                float dy = b->y - a->y;
                float aw, ah, bw, bh;
                fish_extents(a, &aw, &ah);
                fish_extents(b, &bw, &bh);
                float overlap_x = aw + bw - fabsf(dx);
                float overlap_y = ah + bh - fabsf(dy);
                if (overlap_x <= 0 || overlap_y <= 0) continue;
                if (overlap_x < overlap_y) {
                    float push = copysignf(overlap_x * 0.5f, dx);
                    a->x -= push;
                    b->x += push;
                } else {
                    float push = copysignf(overlap_y * 0.5f, dy);
                    a->y -= push;
                    b->y += push;
                }
                keep_in_tank(a);
                keep_in_tank(b);
            }
        }
    }
}

static void invalidate_world(float depth, float x, float y, float half_width, float half_height)
{
    view_plane_t plane = view_plane(depth);
    lv_point_t at = project(plane, x, y);
    invalidate(at.x, at.y, (int)ceilf(half_width * plane.scale_x) + 2,
               (int)ceilf(half_height * plane.scale_y) + 2);
}

static void invalidate_fish(const fish_t *fish)
{
    float width, height;
    fish_extents(fish, &width, &height);
    invalidate_world(fish->depth, fish->x, fish->y, width, height);
}

static void hide_fish_status(void)
{
    s_inspected_fish = -1;
    lv_obj_set_hidden(s_status, true);
}

static void update_fish_status(uint64_t uptime_ms)
{
    if (s_inspected_fish < 0) return;
    if (uptime_ms >= s_status_until_ms) {
        hide_fish_status();
        return;
    }

    const fish_t *fish = &s_fish[s_inspected_fish];
    int pellets = s_saved.roster.growth.fish[s_inspected_fish].pellets_today;
    if (s_status_size == fish->size && s_status_pellets == pellets) return;
    const fish_profile_t *profile = &fish_catalog[fish->species];
    int limit = profile->daily_limit;
    lv_label_set_text_fmt(s_status, "%s - %s\n%s | %s\nSize %d px   |   %d/%d pellets today",
                          fish->name, pellets >= limit ? "Satisfied" : "Hungry",
                          profile->common_name, profile->kind, fish->size * 2, pellets, limit);
    s_status_size = fish->size;
    s_status_pellets = pellets;
}

static void animate_camera(void)
{
    float yaw_delta = s_camera_target_yaw - s_camera_yaw;
    float pitch_delta = s_camera_target_pitch - s_camera_pitch;
    if (yaw_delta == 0 && pitch_delta == 0) return;
    s_camera_yaw = fabsf(yaw_delta) < 0.002f
        ? s_camera_target_yaw : s_camera_yaw + yaw_delta * 0.30f;
    s_camera_pitch = fabsf(pitch_delta) < 0.002f
        ? s_camera_target_pitch : s_camera_pitch + pitch_delta * 0.30f;
    s_camera_sine_yaw = sinf(s_camera_yaw);
    s_camera_sine_pitch = sinf(s_camera_pitch);
    s_camera_yaw_amount = fabsf(s_camera_sine_yaw) / sinf(MAX_ORBIT_YAW);
    s_camera_pitch_amount = fabsf(s_camera_sine_pitch) / sinf(MAX_ORBIT_PITCH);
    lv_obj_invalidate(s_tank);
}

static void animate(lv_timer_t *timer)
{
    (void)timer;
    s_phase += 0.045f;
    animate_camera();
    for (int i = 0; i < PELLET_COUNT; i++) {
        pellet_t *pellet = &s_pellets[i];
        if (!pellet->frames_left) continue;
        invalidate_world(FOOD_DEPTH, pellet->x, pellet->y, 7, 7);
        pellet->x = LV_CLAMP(0, pellet->x + pellet->drift, APP_SCREEN_W - 1);
        pellet->drift *= 0.965f;
        if (pellet->y < s_tank_profile->floor_y - 3) pellet->y = fminf(pellet->y + 1.55f, s_tank_profile->floor_y - 3);
        pellet->frames_left--;
    }
    for (unsigned i = 0; i < s_fish_count; i++) invalidate_fish(&s_fish[i]);
    time_t now = time(NULL);
    uint64_t uptime_ms = app_uptime_ms();
    refresh_growth(uptime_ms, now);
    float yields[AQUARIUM_MAX_FISH];
    for (unsigned i = 0; i < s_fish_count; i++) yields[i] = predict_yield(i);
    for (unsigned i = 0; i < s_fish_count; i++) {
        swim(i, yields[i]);
        keep_in_tank(&s_fish[i]);
    }
    if (s_growth_dirty) {
        write_growth(now);
        s_growth_dirty = false;
    }
    update_fish_status(uptime_ms);
    separate_fish();
    for (unsigned i = 0; i < s_fish_count; i++) {
        advance_wall_crossing(&s_fish[i]);
        invalidate_fish(&s_fish[i]);
    }
    if (s_ripple_age > 0) {
        invalidate(s_ripple.x, s_ripple.y, 41, 41);
        s_ripple_age--;
    }
    const tank_profile_t *tank = s_tank_profile;
    for (size_t i = 0; i < tank->ribbon_count; i++) {
        const tank_ribbon_t *ribbon = &tank->ribbons[i];
        int half_height = (ribbon->height + 2) / 2;
        invalidate_world(RIBBON_DEPTH, ribbon->x, tank->floor_y + 8 - half_height,
                         abs(ribbon->lean) + 30, half_height);
    }
    for (size_t i = 0; i < tank->stem_count; i++) {
        const tank_stem_t *stem = &tank->stems[i];
        int half_height = (stem->height + 16) / 2;
        invalidate_world(STEM_DEPTH, stem->x, tank->floor_y + 4 - half_height, 40, half_height + 3);
    }
}

static void touch(lv_event_t *event)
{
    lv_point_t point;
    lv_indev_get_point(lv_indev_active(), &point);
    switch (lv_event_get_code(event)) {
    case LV_EVENT_PRESSED:
        s_touch_start = point;
        s_touch_fish = fish_at(point);
        s_touch_moved = false;
        s_orbit_drag = false;
        s_drag_yaw = s_camera_target_yaw;
        s_drag_pitch = s_camera_target_pitch;
        return;
    case LV_EVENT_PRESSING: {
        int dx = point.x - s_touch_start.x, dy = point.y - s_touch_start.y;
        if (!s_touch_moved && (abs(dx) > 12 || abs(dy) > 12)) {
            s_touch_moved = true;
            s_orbit_drag = true;
        }
        if (s_orbit_drag) {
            s_camera_target_yaw = LV_CLAMP(-MAX_ORBIT_YAW, s_drag_yaw - dx * ORBIT_YAW_PER_PIXEL, MAX_ORBIT_YAW);
            s_camera_target_pitch = LV_CLAMP(-MAX_ORBIT_PITCH, s_drag_pitch - dy * ORBIT_PITCH_PER_PIXEL, MAX_ORBIT_PITCH);
        }
        return;
    }
    case LV_EVENT_LONG_PRESSED:
        if (!s_touch_moved && abs(point.x - s_touch_start.x) <= 12 &&
            abs(point.y - s_touch_start.y) <= 12) {
            lv_indev_wait_release(lv_indev_active());
            settings_ui_open();
        }
        return;
    case LV_EVENT_SHORT_CLICKED:
        if (s_touch_moved || abs(point.x - s_touch_start.x) > 12 ||
            abs(point.y - s_touch_start.y) > 12) return;
        break;
    default:
        return;
    }

    if (s_touch_fish >= 0) {
        uint64_t now = app_uptime_ms();
        s_inspected_fish = s_touch_fish;
        s_status_size = -1;
        s_status_until_ms = now + FISH_STATUS_MS;
        update_fish_status(now);
        lv_obj_set_hidden(s_status, false);
        return;
    }

    hide_fish_status();
    if (s_ripple_age > 0) invalidate(s_ripple.x, s_ripple.y, 41, 41);
    s_ripple = point;
    s_ripple_age = 16;
    invalidate(point.x, point.y, 41, 41);

    float food_x, food_y;
    unproject(view_plane(FOOD_DEPTH), point, &food_x, &food_y);
    const float drift[] = {0, -0.72f, 0.72f, -1.15f, 1.15f, 0.42f};
    int dropped = 0;
    for (int i = 0; i < PELLET_COUNT && dropped < PELLETS_PER_TAP; i++) {
        if (s_pellets[i].frames_left) continue;
        s_pellets[i] = (pellet_t){food_x, food_y, drift[dropped], PELLET_LIFETIME};
        dropped++;
    }
}

static void apply_tank_profile(size_t index)
{
    s_tank_profile = &aquarium_tank_profiles[index];
    lv_obj_set_style_bg_color(s_tank, lv_color_hex(s_tank_profile->background_top), 0);
    lv_obj_set_style_bg_grad_color(s_tank, lv_color_hex(s_tank_profile->background_bottom), 0);
    lv_obj_invalidate(s_tank);
}

static size_t load_tank_profile(void)
{
    char id[TANK_PROFILE_ID_CAPACITY];
    size_t length = sizeof(id);
    nvs_handle_t storage;
    if (nvs_open("aquarium", NVS_READONLY, &storage) != ESP_OK) return aquarium_default_tank_profile;
    esp_err_t result = nvs_get_str(storage, "tank_profile", id, &length);
    nvs_close(storage);
    if (result == ESP_OK) {
        for (size_t i = 0; i < aquarium_tank_profile_count; i++) {
            if (strcmp(aquarium_tank_profiles[i].id, id) == 0) return i;
        }
    }
    return aquarium_default_tank_profile;
}

size_t aquarium_current_tank_profile(void)
{
    return (size_t)(s_tank_profile - aquarium_tank_profiles);
}

bool aquarium_set_tank_profile(size_t index)
{
    if (index >= aquarium_tank_profile_count) return false;
    if (index == aquarium_current_tank_profile()) return true;

    nvs_handle_t storage;
    esp_err_t result = nvs_open("aquarium", NVS_READWRITE, &storage);
    if (result == ESP_OK) {
        result = nvs_set_str(storage, "tank_profile", aquarium_tank_profiles[index].id);
        if (result == ESP_OK) result = nvs_commit(storage);
        nvs_close(storage);
    }
    if (result != ESP_OK) {
        ESP_LOGW("aquarium", "Tank profile save failed: %s", esp_err_to_name(result));
        return false;
    }
    apply_tank_profile(index);
    return true;
}

void aquarium_create(lv_obj_t *screen)
{
    load_growth();
    s_tank = lv_obj_create(screen);
    lv_obj_remove_style_all(s_tank);
    lv_obj_set_size(s_tank, APP_SCREEN_W, APP_SCREEN_H);
    apply_tank_profile(load_tank_profile());
    lv_obj_set_style_bg_grad_dir(s_tank, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_tank, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(s_tank, false);
    lv_obj_set_hidden(s_tank, true);
    lv_obj_set_clickable(s_tank, true);
    lv_obj_set_gesture_bubble(s_tank, true);
    lv_obj_add_event_cb(s_tank, draw_tank, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(s_tank, touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_tank, touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_tank, touch, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_tank, touch, LV_EVENT_LONG_PRESSED, NULL);
    s_status = lv_label_create(s_tank);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_status, lv_color_hex(0xE6F4F1), 0);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(s_status, lv_color_hex(0x0F2229), 0);
    lv_obj_set_style_bg_opa(s_status, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_status, 10, 0);
    lv_obj_set_style_pad_hor(s_status, 18, 0);
    lv_obj_set_style_pad_ver(s_status, 10, 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 16);
    lv_obj_set_clickable(s_status, false);
    hide_fish_status();

    s_timer = lv_timer_create(animate, FRAME_MS, NULL);
    lv_timer_pause(s_timer);
}

void aquarium_show(bool visible)
{
    if (visible) {
        s_orbit_drag = false;
        lv_obj_set_hidden(s_tank, false);
        lv_timer_resume(s_timer);
    } else {
        lv_timer_pause(s_timer);
        hide_fish_status();
        lv_obj_set_hidden(s_tank, true);
    }
}

bool aquarium_is_visible(void)
{
    return !lv_obj_is_hidden(s_tank);
}
