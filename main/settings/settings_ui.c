/* Settings pages (menu, Wi-Fi, password, display, time zone, aquarium) for the 1024x600 panel.
 * All functions run in the LVGL task; Wi-Fi work happens in wifi_service task. */
#include "settings_ui.h"
#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "aquarium.h"
#include "fish_catalog.h"
#include "tank_profile.h"
#include "brightness.h"
#include "clock_views.h"
#include "clock_prefs.h"
#include "wifi_service.h"

#define HEADER_H 88
#define MARGIN 24
#define POLL_MS 200
#define PASSWORD_MIN 8
#define PASSWORD_MAX 64
#define SPECIES_PAGE_SIZE 7
#define COLOR_BG lv_color_black()
#define COLOR_PANEL lv_color_hex(0x242424)
#define COLOR_LIST lv_color_hex(0x181818)
#define COLOR_TEXT lv_color_hex(0xEEEEEE)
#define COLOR_DIM lv_color_hex(0x8C8C8C)

typedef enum {
    PAGE_HOME, PAGE_SETTINGS, PAGE_AQUARIUM, PAGE_FISH_CATALOG, PAGE_SELECTED_FISH,
    PAGE_TANK_PROFILES, PAGE_CLOCK, PAGE_WIFI, PAGE_PASSWORD, PAGE_ZONE, PAGE_BRIGHTNESS,
} page_t;

static struct {
    lv_obj_t *root, *heading, *menu, *clock, *networks, *password, *brightness, *zones, *zone_list;
    lv_obj_t *aquarium, *catalog, *species_list, *fish_hint, *fish_preview, *fish_info;
    lv_obj_t *fish_name, *fish_keyboard, *fish_add, *fish_next;
    lv_obj_t *fish_search, *species_previous, *species_more, *species_page_label;
    lv_obj_t *selected_fish, *selected_list, *selected_hint;
    lv_obj_t *tank_profiles, *tank_list, *tank_hint, *tank_preview;
    size_t species, draft_count, species_page;
    size_t visible_species[SPECIES_PAGE_SIZE], visible_species_count;
    aquarium_fish_entry_t draft[AQUARIUM_MAX_FISH];
    lv_obj_t *net_status, *list, *ssid_label, *textarea, *hint, *keyboard;
    lv_obj_t *bright_value, *bright_hint, *slider, *dim_switch, *face_buttons[CLOCK_FACE_COUNT];
    page_t page;
    bool return_to_aquarium;
    wifi_service_snapshot_t net;
    char selected_ssid[33];
    unsigned rendered_revision;
} ui;

static void highlight_face(void);
static void highlight_zone(void);
static void refresh_fish_picker(void);
static void refresh_tank_picker(bool reveal_selected);
static void draw_fish_preview(lv_event_t *event);
static void draw_tank_preview(lv_event_t *event);

static void show_page(page_t page)
{
    if (ui.page == PAGE_PASSWORD && page != PAGE_PASSWORD) lv_textarea_set_text(ui.textarea, "");
    if (page != PAGE_FISH_CATALOG) lv_obj_set_hidden(ui.fish_keyboard, true);
    ui.page = page;
    lv_obj_set_hidden(ui.root, page == PAGE_HOME);
    lv_obj_set_hidden(ui.menu, page != PAGE_SETTINGS);
    lv_obj_set_hidden(ui.clock, page != PAGE_CLOCK);
    lv_obj_set_hidden(ui.networks, page != PAGE_WIFI);
    lv_obj_set_hidden(ui.password, page != PAGE_PASSWORD);
    lv_obj_set_hidden(ui.brightness, page != PAGE_BRIGHTNESS);
    lv_obj_set_hidden(ui.zones, page != PAGE_ZONE);
    lv_obj_set_hidden(ui.aquarium, page != PAGE_AQUARIUM);
    lv_obj_set_hidden(ui.catalog, page != PAGE_FISH_CATALOG);
    lv_obj_set_hidden(ui.selected_fish, page != PAGE_SELECTED_FISH);
    lv_obj_set_hidden(ui.tank_profiles, page != PAGE_TANK_PROFILES);
    static const char *const titles[] = {
        [PAGE_HOME] = "", [PAGE_SETTINGS] = "Settings", [PAGE_AQUARIUM] = "Aquarium",
        [PAGE_FISH_CATALOG] = "Fish catalog", [PAGE_SELECTED_FISH] = "Selected fish",
        [PAGE_TANK_PROFILES] = "Tank profiles", [PAGE_CLOCK] = "Clock", [PAGE_WIFI] = "Wi-Fi",
        [PAGE_PASSWORD] = "Password", [PAGE_ZONE] = "Time zone", [PAGE_BRIGHTNESS] = "Brightness",
    };
    lv_label_set_text(ui.heading, titles[page]);
    if (page == PAGE_BRIGHTNESS) {
        char value[12];
        snprintf(value, sizeof(value), "%d%%", brightness_get_percent());
        lv_label_set_text(ui.bright_value, value);
        lv_label_set_text(ui.bright_hint, "Drag to adjust. Saved automatically.");
        lv_slider_set_value(ui.slider, brightness_get_percent(), LV_ANIM_OFF);
        if (clock_prefs_auto_dim()) lv_obj_add_state(ui.dim_switch, LV_STATE_CHECKED);
        else lv_obj_remove_state(ui.dim_switch, LV_STATE_CHECKED);
    }
    if (page == PAGE_CLOCK) highlight_face();
    if (page == PAGE_ZONE) highlight_zone();
    if (page == PAGE_FISH_CATALOG) refresh_fish_picker();
    if (page == PAGE_TANK_PROFILES) refresh_tank_picker(true);
    if (page == PAGE_PASSWORD) {
        lv_label_set_text(ui.ssid_label, ui.selected_ssid);
        lv_label_set_text(ui.hint, "8-63 characters, or 64 hex digits");
        lv_textarea_set_text(ui.textarea, "");
    }
}

static void request_scan(void)
{
    show_page(PAGE_WIFI);
    lv_label_set_text(ui.net_status, wifi_service_request_scan() != 0 ? "Wi-Fi busy. Tap Refresh to retry." : "Scanning...");
}

static void network_clicked(lv_event_t *e)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (ui.page != PAGE_WIFI || index >= ui.net.count || ui.net.scanning) return;
    const wifi_service_ap_t *ap = &ui.net.access_points[index];
    if (!ap->supported) { lv_label_set_text(ui.net_status, "This security type is not supported."); return; }
    snprintf(ui.selected_ssid, sizeof(ui.selected_ssid), "%s", ap->ssid);
    bool retry = ui.net.state == WIFI_SERVICE_FAILED && !strcmp(ap->ssid, ui.net.ssid);
    if (ap->secured && (!ap->saved || retry)) show_page(PAGE_PASSWORD);
    else if (wifi_service_request_connect(ap->ssid, ap->secured ? NULL : "") != 0)
        lv_label_set_text(ui.net_status, "Wi-Fi busy. Try again.");
    else lv_label_set_text(ui.net_status, "Connecting...");
}

static void render_networks(void)
{
    lv_obj_clean(ui.list);
    for (size_t i = 0; i < ui.net.count; ++i) {
        const wifi_service_ap_t *ap = &ui.net.access_points[i];
        const char *status = !ap->supported ? "Unsupported security"
            : ui.net.state == WIFI_SERVICE_CONNECTED && !strcmp(ap->ssid, ui.net.ssid) ? "Connected"
            : ap->saved ? "Saved" : ap->secured ? "Password required" : "Open";
        char label[112];
        snprintf(label, sizeof(label), "%s\n%s   %d dBm", ap->ssid, status, ap->rssi);
        lv_obj_t *button = lv_list_add_button(ui.list, NULL, label);
        lv_obj_set_style_bg_color(button, COLOR_LIST, 0);
        lv_obj_set_style_text_color(button, COLOR_TEXT, 0);
        lv_obj_set_style_text_font(button, &lv_font_montserrat_24, 0);
        lv_obj_set_style_border_width(button, 0, 0);
        lv_obj_add_event_cb(button, network_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
}

static void poll_network(lv_timer_t *timer)
{
    (void)timer;
    if (ui.page != PAGE_WIFI) return;
    if (wifi_service_read_snapshot(&ui.net) != 0) {
        lv_label_set_text(ui.net_status, "Wi-Fi unavailable. Restart to retry.");
        return;
    }
    if (ui.net.revision == ui.rendered_revision) return;
    ui.rendered_revision = ui.net.revision;
    char message[128];
    if (ui.net.scanning) snprintf(message, sizeof(message), "Scanning...");
    else if (ui.net.state == WIFI_SERVICE_CONNECTED) snprintf(message, sizeof(message), "%s: %s", ui.net.message, ui.net.ssid);
    else snprintf(message, sizeof(message), "%s", ui.net.message);
    if (!ui.net.scanning && !ui.net.count && ui.net.state == WIFI_SERVICE_IDLE)
        snprintf(message, sizeof(message), "No networks found. Tap Refresh.");
    lv_label_set_text(ui.net_status, message);
    render_networks();
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    if (ui.page == PAGE_BRIGHTNESS && brightness_save() != 0) {
        lv_label_set_text(ui.bright_hint, "Could not save. Tap Back to retry.");
        return;
    }
    if (ui.page == PAGE_FISH_CATALOG &&
        !lv_obj_is_hidden(ui.fish_keyboard)) {
        lv_obj_set_hidden(ui.fish_keyboard, true);
        return;
    }
    if (ui.page == PAGE_SELECTED_FISH) {
        show_page(PAGE_FISH_CATALOG);
        return;
    }
    if (ui.page == PAGE_TANK_PROFILES || ui.page == PAGE_FISH_CATALOG) {
        show_page(PAGE_AQUARIUM);
        return;
    }
    if (ui.page == PAGE_SETTINGS) {
        show_page(PAGE_HOME);
        if (ui.return_to_aquarium) aquarium_show(true);
        return;
    }
    show_page(ui.page == PAGE_PASSWORD ? PAGE_WIFI : PAGE_SETTINGS);
}

static void open_wifi_clicked(lv_event_t *e) { (void)e; ui.rendered_revision = UINT32_MAX; request_scan(); }
static void highlight_face(void)
{
    for (int i = 0; i < CLOCK_FACE_COUNT; ++i)
        lv_obj_set_style_bg_color(ui.face_buttons[i],
                                  i == clock_prefs_face() ? lv_color_hex(0x2F6FDE) : COLOR_PANEL, 0);
}

static void highlight_zone(void)
{
    for (int i = 0; i < CLOCK_PREFS_ZONE_COUNT; ++i) {
        lv_obj_t *button = lv_obj_get_child(ui.zone_list, i);
        lv_obj_set_style_bg_color(button, i == clock_prefs_zone() ? lv_color_hex(0x2F6FDE) : COLOR_LIST, 0);
    }
}

static void face_clicked(lv_event_t *e)
{
    clock_views_select((int)(uintptr_t)lv_event_get_user_data(e));
    highlight_face();
}

static void dim_toggled(lv_event_t *e)
{
    clock_prefs_set_auto_dim(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void zone_clicked(lv_event_t *e)
{
    clock_prefs_set_zone((int)(uintptr_t)lv_event_get_user_data(e));
    highlight_zone();
}

static void select_application_clicked(lv_event_t *e)
{
    bool aquarium = (uintptr_t)lv_event_get_user_data(e) != 0;
    ui.return_to_aquarium = false;
    show_page(PAGE_HOME);
    aquarium_show(aquarium);
}

static void slider_changed(lv_event_t *e)
{
    (void)e;
    if (ui.page != PAGE_BRIGHTNESS) return;
    int error = brightness_set_percent((int)lv_slider_get_value(ui.slider));
    char value[12];
    snprintf(value, sizeof(value), "%d%%", brightness_get_percent());
    lv_label_set_text(ui.bright_value, value);
    if (error) {
        lv_label_set_text(ui.bright_hint, "Could not change brightness. Try again.");
        lv_slider_set_value(ui.slider, brightness_get_percent(), LV_ANIM_OFF);
    } else lv_label_set_text(ui.bright_hint, "Drag to adjust. Saved automatically.");
}

static void slider_released(lv_event_t *e)
{
    (void)e;
    if (ui.page == PAGE_BRIGHTNESS && brightness_save() != 0)
        lv_label_set_text(ui.bright_hint, "Could not save. Tap Back to retry.");
}

static void password_ready(lv_event_t *e)
{
    (void)e;
    char password[PASSWORD_MAX + 1];
    snprintf(password, sizeof(password), "%s", lv_textarea_get_text(ui.textarea));
    if (strlen(password) >= PASSWORD_MIN && wifi_service_request_connect(ui.selected_ssid, password) == 0) {
        show_page(PAGE_WIFI);
        lv_label_set_text(ui.net_status, "Connecting...");
    } else lv_label_set_text(ui.hint, "Check password length, then try OK again.");
    memset(password, 0, sizeof(password));
}

static void refresh_fish_picker(void)
{
    for (size_t i = 0; i < ui.visible_species_count; i++) {
        lv_obj_t *button = lv_obj_get_child(ui.species_list, (int32_t)i);
        lv_obj_set_style_bg_color(button, ui.visible_species[i] == ui.species
                                  ? lv_color_hex(0x2F6FDE) : COLOR_LIST, 0);
    }
    const fish_profile_t *profile = &fish_catalog[ui.species];
    lv_label_set_text_fmt(ui.fish_info, "%s\n%s", profile->common_name,
                          profile->scientific_name ? profile->scientific_name : profile->kind);
    lv_obj_invalidate(ui.fish_preview);
    lv_label_set_text_fmt(lv_obj_get_child(ui.fish_next, 0), "Next (%u) >", (unsigned)ui.draft_count);
    if (ui.draft_count < AQUARIUM_MAX_FISH) {
        lv_obj_remove_state(ui.fish_add, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(ui.fish_add, LV_STATE_DISABLED);
        lv_label_set_text(ui.fish_hint, "Tank is full. Remove fish on the next page.");
    }
}

static void open_page_clicked(lv_event_t *e)
{
    show_page((page_t)(uintptr_t)lv_event_get_user_data(e));
}

static void render_species_page(void);

static void open_fish_catalog_clicked(lv_event_t *e)
{
    (void)e;
    ui.draft_count = aquarium_fish_count();
    for (unsigned i = 0; i < ui.draft_count; i++) ui.draft[i] = aquarium_get_fish(i);
    ui.species = ui.draft[0].species;
    lv_textarea_set_text(ui.fish_name, "");
    lv_label_set_text(ui.fish_hint, "");
    lv_textarea_set_text(ui.fish_search, "");
    ui.species_page = ui.species / SPECIES_PAGE_SIZE;
    render_species_page();
    show_page(PAGE_FISH_CATALOG);
}

static void fish_species_clicked(lv_event_t *e)
{
    ui.species = (size_t)(uintptr_t)lv_event_get_user_data(e);
    lv_obj_set_hidden(ui.fish_keyboard, true);
    refresh_fish_picker();
}

static void render_species_page(void)
{
    const char *query = lv_textarea_get_text(ui.fish_search);
    const size_t first = ui.species_page * SPECIES_PAGE_SIZE;
    size_t matches = 0;
    ui.visible_species_count = 0;
    lv_obj_clean(ui.species_list);
    for (size_t i = 0; i < fish_catalog_count; i++) {
        const fish_profile_t *fish = &fish_catalog[i];
        if (*query && !strcasestr(fish->common_name, query) &&
            (!fish->scientific_name || !strcasestr(fish->scientific_name, query))) continue;
        size_t match = matches++;
        if (match < first || match >= first + SPECIES_PAGE_SIZE) continue;
        ui.visible_species[ui.visible_species_count++] = i;
        lv_obj_t *button = lv_list_add_button(ui.species_list, NULL, fish->common_name);
        lv_obj_set_height(button, 48);
        lv_obj_set_style_text_color(button, COLOR_TEXT, 0);
        lv_obj_set_style_text_font(button, &lv_font_montserrat_20, 0);
        lv_obj_set_style_border_width(button, 0, 0);
        lv_obj_add_event_cb(button, fish_species_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
    if (matches) {
        lv_label_set_text_fmt(ui.species_page_label, "%u–%u / %u", (unsigned)(first + 1),
                              (unsigned)(first + ui.visible_species_count), (unsigned)matches);
    } else {
        lv_label_set_text(ui.species_page_label, "No matches");
    }
    if (first) lv_obj_remove_state(ui.species_previous, LV_STATE_DISABLED);
    else lv_obj_add_state(ui.species_previous, LV_STATE_DISABLED);
    if (first + SPECIES_PAGE_SIZE < matches) lv_obj_remove_state(ui.species_more, LV_STATE_DISABLED);
    else lv_obj_add_state(ui.species_more, LV_STATE_DISABLED);
    refresh_fish_picker();
}

static void search_fish_changed(lv_event_t *e)
{
    (void)e;
    if (ui.page != PAGE_FISH_CATALOG) return;
    ui.species_page = 0;
    render_species_page();
}

static void species_page_clicked(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == ui.species_previous) ui.species_page--;
    else ui.species_page++;
    render_species_page();
}

static void show_fish_keyboard(lv_event_t *e)
{
    lv_keyboard_set_textarea(ui.fish_keyboard, lv_event_get_target_obj(e));
    lv_obj_set_hidden(ui.fish_keyboard, false);
}

static void close_fish_keyboard(lv_event_t *e)
{
    (void)e;
    lv_obj_set_hidden(ui.fish_keyboard, true);
}

static void add_fish_clicked(lv_event_t *e)
{
    (void)e;
    if (ui.draft_count >= AQUARIUM_MAX_FISH) return;
    const char *name = lv_textarea_get_text(ui.fish_name);
    while (*name == ' ') name++;
    size_t length = strlen(name);
    while (length > 0 && name[length - 1] == ' ') length--;
    if (length == 0 || length >= AQUARIUM_NAME_CAPACITY) {
        lv_label_set_text(ui.fish_hint, "Enter a name for this fish.");
        return;
    }
    aquarium_fish_entry_t *entry = &ui.draft[ui.draft_count++];
    *entry = (aquarium_fish_entry_t){.species = ui.species, .original_slot = -1};
    memcpy(entry->name, name, length);
    lv_textarea_set_text(ui.fish_name, "");
    lv_label_set_text(ui.fish_hint, "Fish added to the selection.");
    refresh_fish_picker();
}

static void render_selected_fish(void);

static void remove_fish_clicked(lv_event_t *e)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (index >= ui.draft_count || ui.draft_count <= 1) return;
    ui.draft_count--;
    memmove(&ui.draft[index], &ui.draft[index + 1],
            (ui.draft_count - index) * sizeof(ui.draft[0]));
    render_selected_fish();
    lv_label_set_text(ui.fish_hint, "");
}

static void review_fish_clicked(lv_event_t *e)
{
    (void)e;
    show_page(PAGE_SELECTED_FISH);
    render_selected_fish();
    lv_obj_scroll_to_y(ui.selected_list, 0, LV_ANIM_OFF);
}

static void confirm_fish_clicked(lv_event_t *e)
{
    (void)e;
    if (aquarium_save_roster(ui.draft, ui.draft_count)) show_page(PAGE_AQUARIUM);
    else lv_label_set_text(ui.selected_hint, "Could not save fish. Tap Confirm to retry.");
}

static void make_all_fish_hungry_clicked(lv_event_t *e)
{
    lv_obj_t *status = lv_event_get_user_data(e);
    lv_label_set_text(status, aquarium_make_all_fish_hungry()
        ? "Fish are hungry again."
        : "Could not reset appetites. Tap again to retry.");
}

static void refresh_tank_picker(bool reveal_selected)
{
    size_t current = aquarium_current_tank_profile();
    for (size_t i = 0; i < aquarium_tank_profile_count; i++) {
        lv_obj_t *button = lv_obj_get_child(ui.tank_list, (int32_t)i);
        lv_obj_set_style_bg_color(button, i == current ? lv_color_hex(0x2F6FDE) : COLOR_LIST, 0);
    }
    lv_obj_invalidate(ui.tank_preview);
    lv_label_set_text_fmt(ui.tank_hint, "Current profile: %s", aquarium_tank_profiles[current].name);
    if (reveal_selected) {
        lv_obj_update_layout(ui.tank_list);
        lv_obj_scroll_to_view(lv_obj_get_child(ui.tank_list, (int32_t)current), LV_ANIM_OFF);
    }
}

static void tank_profile_clicked(lv_event_t *e)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (aquarium_set_tank_profile(index)) {
        refresh_tank_picker(false);
    } else {
        lv_label_set_text(ui.tank_hint, "Could not save this profile. Tap the profile to retry.");
    }
}

static void preview_triangle(lv_layer_t *layer, lv_point_t a, lv_point_t b,
                             lv_point_t c, uint32_t color)
{
    lv_draw_triangle_dsc_t triangle;
    lv_draw_triangle_dsc_init(&triangle);
    triangle.p[0] = (lv_point_precise_t){a.x, a.y};
    triangle.p[1] = (lv_point_precise_t){b.x, b.y};
    triangle.p[2] = (lv_point_precise_t){c.x, c.y};
    triangle.color = lv_color_hex(color);
    lv_draw_triangle(layer, &triangle);
}

static void draw_fish_preview(lv_event_t *event)
{
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    size_t species = ui.species;
    const fish_profile_t *profile = &fish_catalog[species];
    const fish_shape_t *shape = profile->shape;
    if (!shape || shape->body_count < 3) return;
    int center_x = (area.x1 + area.x2) / 2;
    int center_y = (area.y1 + area.y2) / 2;
    float height = profile->art_height_percent / 100.0f;
    float scale = LV_MIN(1.15f, LV_MIN(
        (area.x2 - area.x1 - 24) / (2.0f * shape->half_width),
        (area.y2 - area.y1 - 24) / (2.0f * shape->half_height * height)));
    float y_scale = scale * height;
    fish_palette_t palette = aquarium_fish_palette(species);
    for (size_t i = 0; i < shape->layer_count; i++) {
        const fish_shape_layer_t *part = &shape->layers[i];
        uint32_t color = aquarium_fish_color(palette, part->paint, part->color);
        if (part->lines) {
            lv_draw_line_dsc_t line;
            lv_draw_line_dsc_init(&line);
            line.color = lv_color_hex(color);
            line.opa = part->opacity;
            line.width = 2;
            for (size_t j = 0; j + 1 < part->count; j += 2) {
                line.p1 = (lv_point_precise_t){
                    center_x + (int)(part->points[j].x * scale),
                    center_y + (int)(part->points[j].y * y_scale)};
                line.p2 = (lv_point_precise_t){
                    center_x + (int)(part->points[j + 1].x * scale),
                    center_y + (int)(part->points[j + 1].y * y_scale)};
                lv_draw_line(layer, &line);
            }
        } else if (part->count >= 3) {
            lv_point_t first = {center_x + (int)(part->points[0].x * scale),
                                center_y + (int)(part->points[0].y * y_scale)};
            for (size_t j = 1; j + 1 < part->count; j++) {
                lv_point_t b = {center_x + (int)(part->points[j].x * scale),
                                center_y + (int)(part->points[j].y * y_scale)};
                lv_point_t c = {center_x + (int)(part->points[j + 1].x * scale),
                                center_y + (int)(part->points[j + 1].y * y_scale)};
                preview_triangle(layer, first, b, c, color);
            }
        }
    }
    int eye_x = center_x + (int)(shape->eye.x * scale);
    int eye_y = center_y + (int)(shape->eye.y * y_scale);
    lv_draw_rect_dsc_t eye;
    lv_draw_rect_dsc_init(&eye);
    uint32_t eye_color = aquarium_fish_color(palette, shape->eye_paint, shape->eye_color);
    eye.bg_color = lv_color_hex(eye_color);
    eye.radius = LV_RADIUS_CIRCLE;
    lv_area_t eye_area = {eye_x - 3, eye_y - 3, eye_x + 3, eye_y + 3};
    lv_draw_rect(layer, &eye, &eye_area);
    eye.bg_color = lv_color_hex(0x111823);
    eye_area = (lv_area_t){eye_x - 2, eye_y - 2, eye_x + 2, eye_y + 2};
    lv_draw_rect(layer, &eye, &eye_area);
}

static void draw_tank_preview(lv_event_t *event)
{
    lv_obj_t *object = lv_event_get_target_obj(event);
    lv_area_t area;
    lv_obj_get_coords(object, &area);
    aquarium_draw_tank_preview(lv_event_get_layer(event), &area);
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    return label;
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, int w, int h, lv_event_cb_t cb)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, w, h);
    lv_obj_set_style_bg_color(button, COLOR_PANEL, 0);
    lv_obj_set_style_radius(button, 12, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    if (cb) lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = make_label(button, text, &lv_font_montserrat_24, COLOR_TEXT);
    lv_obj_center(label);
    return button;
}

static lv_obj_t *make_page(lv_obj_t *parent)
{
    lv_obj_t *page = lv_obj_create(parent);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, APP_SCREEN_W, APP_SCREEN_H - HEADER_H);
    lv_obj_set_pos(page, 0, HEADER_H);
    lv_obj_set_scrollable(page, false);
    return page;
}

static void render_selected_fish(void)
{
    lv_obj_clean(ui.selected_list);
    for (size_t i = 0; i < ui.draft_count; i++) {
        const aquarium_fish_entry_t *entry = &ui.draft[i];
        lv_obj_t *row = lv_obj_create(ui.selected_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_size(row, lv_pct(100), 64);
        lv_obj_set_style_bg_color(row, COLOR_LIST, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_t *name = make_label(row, entry->name, &lv_font_montserrat_24, COLOR_TEXT);
        lv_obj_set_size(name, 740, 30);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_pos(name, 16, 5);
        lv_obj_t *species = make_label(row, fish_catalog[entry->species].common_name,
                                       &lv_font_montserrat_20, COLOR_DIM);
        lv_obj_set_pos(species, 16, 35);
        lv_obj_t *remove = make_button(row, "Remove", 160, 50, NULL);
        lv_obj_align(remove, LV_ALIGN_RIGHT_MID, -12, 0);
        lv_obj_add_event_cb(remove, remove_fish_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        if (ui.draft_count <= 1) lv_obj_add_state(remove, LV_STATE_DISABLED);
    }
    lv_label_set_text_fmt(ui.selected_hint, "%u of %u fish selected",
                          (unsigned)ui.draft_count, AQUARIUM_MAX_FISH);
}

static lv_obj_t *make_menu_row(lv_obj_t *parent, const char *text, int y, lv_event_cb_t callback)
{
    lv_obj_t *button = make_button(parent, text, APP_SCREEN_W - 2 * MARGIN, 68, callback);
    lv_obj_set_pos(button, MARGIN, y);
    lv_obj_align(lv_obj_get_child(button, 0), LV_ALIGN_LEFT_MID, MARGIN, 0);
    lv_obj_t *arrow = make_label(button, ">", &lv_font_montserrat_24, COLOR_DIM);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, -MARGIN, 0);
    return button;
}

static void make_page_link(lv_obj_t *parent, const char *text, int y, page_t page)
{
    lv_obj_t *button = make_menu_row(parent, text, y, NULL);
    lv_obj_add_event_cb(button, open_page_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)page);
}

void settings_ui_create(lv_obj_t *screen)
{
    ui.rendered_revision = UINT32_MAX;
    ui.root = lv_obj_create(screen);
    lv_obj_remove_style_all(ui.root);
    lv_obj_set_size(ui.root, APP_SCREEN_W, APP_SCREEN_H);
    lv_obj_set_style_bg_color(ui.root, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(ui.root, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(ui.root, false);
    lv_obj_set_hidden(ui.root, true);

    lv_obj_t *back = make_button(ui.root, "Back", 130, 60, back_clicked);
    lv_obj_set_pos(back, MARGIN, 14);
    ui.heading = make_label(ui.root, "Settings", &lv_font_montserrat_32, COLOR_TEXT);
    lv_obj_set_pos(ui.heading, 190, 24);

    ui.menu = make_page(ui.root);
    make_page_link(ui.menu, "Aquarium", 12, PAGE_AQUARIUM);
    make_page_link(ui.menu, "Clock", 92, PAGE_CLOCK);
    make_menu_row(ui.menu, "Wi-Fi", 172, open_wifi_clicked);
    make_page_link(ui.menu, "Time zone", 252, PAGE_ZONE);
    make_page_link(ui.menu, "Brightness", 332, PAGE_BRIGHTNESS);

    ui.aquarium = make_page(ui.root);
    make_menu_row(ui.aquarium, "Fish catalog", 12, open_fish_catalog_clicked);
    make_page_link(ui.aquarium, "Tank profiles", 92, PAGE_TANK_PROFILES);
    lv_obj_t *aquarium_app = make_button(ui.aquarium, "Open aquarium", 250, 58, NULL);
    lv_obj_align(aquarium_app, LV_ALIGN_BOTTOM_RIGHT, -MARGIN, -MARGIN);
    lv_obj_add_event_cb(aquarium_app, select_application_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)1);
    lv_obj_t *hungry = make_button(ui.aquarium, "Make fish hungry", 250, 58, NULL);
    lv_obj_set_pos(hungry, MARGIN, 188);
    lv_obj_t *hungry_status = make_label(ui.aquarium, "", &lv_font_montserrat_20, COLOR_DIM);
    lv_obj_set_pos(hungry_status, MARGIN, 260);
    lv_obj_add_event_cb(hungry, make_all_fish_hungry_clicked, LV_EVENT_CLICKED, hungry_status);

    ui.catalog = make_page(ui.root);
    ui.fish_search = lv_textarea_create(ui.catalog);
    lv_textarea_set_one_line(ui.fish_search, true);
    lv_textarea_set_max_length(ui.fish_search, 48);
    lv_textarea_set_placeholder_text(ui.fish_search, "Search fish by name");
    lv_obj_set_size(ui.fish_search, 450, 49);
    lv_obj_set_pos(ui.fish_search, MARGIN, 8);
    lv_obj_set_style_text_font(ui.fish_search, &lv_font_montserrat_20, 0);
    lv_obj_add_event_cb(ui.fish_search, show_fish_keyboard, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(ui.fish_search, search_fish_changed, LV_EVENT_VALUE_CHANGED, NULL);

    ui.species_list = lv_list_create(ui.catalog);
    lv_obj_set_pos(ui.species_list, MARGIN, 65);
    lv_obj_set_size(ui.species_list, 450, 370);
    lv_obj_set_style_bg_color(ui.species_list, COLOR_LIST, 0);
    lv_obj_set_style_border_width(ui.species_list, 0, 0);
    lv_obj_set_style_pad_all(ui.species_list, 4, 0);
    lv_obj_set_style_pad_row(ui.species_list, 4, 0);

    ui.species_previous = make_button(ui.catalog, "<", 68, 49, species_page_clicked);
    lv_obj_set_pos(ui.species_previous, MARGIN, 441);
    ui.species_more = make_button(ui.catalog, ">", 68, 49, species_page_clicked);
    lv_obj_set_pos(ui.species_more, MARGIN + 450 - 68, 441);
    ui.species_page_label = make_label(ui.catalog, "", &lv_font_montserrat_20, COLOR_DIM);
    lv_obj_set_width(ui.species_page_label, 290);
    lv_obj_set_style_text_align(ui.species_page_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(ui.species_page_label, MARGIN + 80, 454);

    ui.fish_preview = lv_obj_create(ui.catalog);
    lv_obj_set_pos(ui.fish_preview, 500, 8);
    lv_obj_set_size(ui.fish_preview, 500, 172);
    lv_obj_set_style_bg_color(ui.fish_preview, COLOR_LIST, 0);
    lv_obj_set_style_bg_opa(ui.fish_preview, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui.fish_preview, lv_color_hex(0x53697D), 0);
    lv_obj_add_event_cb(ui.fish_preview, draw_fish_preview, LV_EVENT_DRAW_MAIN_END, NULL);
    ui.fish_info = make_label(ui.catalog, "", &lv_font_montserrat_20, COLOR_TEXT);
    lv_obj_set_pos(ui.fish_info, 500, 192);
    lv_obj_set_width(ui.fish_info, 500);

    ui.fish_name = lv_textarea_create(ui.catalog);
    lv_textarea_set_one_line(ui.fish_name, true);
    lv_textarea_set_max_length(ui.fish_name, AQUARIUM_NAME_LENGTH);
    lv_textarea_set_placeholder_text(ui.fish_name, "Fish name");
    lv_obj_set_size(ui.fish_name, 500, 52);
    lv_obj_set_pos(ui.fish_name, 500, 246);
    lv_obj_set_style_text_font(ui.fish_name, &lv_font_montserrat_24, 0);
    lv_obj_add_event_cb(ui.fish_name, show_fish_keyboard, LV_EVENT_CLICKED, NULL);
    ui.fish_add = make_button(ui.catalog, "Add fish", 180, 58, add_fish_clicked);
    lv_obj_set_pos(ui.fish_add, 500, 318);
    ui.fish_hint = make_label(ui.catalog, "", &lv_font_montserrat_20, COLOR_DIM);
    lv_obj_set_pos(ui.fish_hint, 500, 388);
    lv_obj_set_width(ui.fish_hint, 500);
    ui.fish_next = make_button(ui.catalog, "", 200, 58, review_fish_clicked);
    lv_obj_set_pos(ui.fish_next, 800, 430);

    ui.fish_keyboard = lv_keyboard_create(ui.catalog);
    lv_keyboard_set_textarea(ui.fish_keyboard, ui.fish_name);
    lv_obj_set_size(ui.fish_keyboard, APP_SCREEN_W, 202);
    lv_obj_align(ui.fish_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(ui.fish_keyboard, close_fish_keyboard, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(ui.fish_keyboard, close_fish_keyboard, LV_EVENT_CANCEL, NULL);

    ui.selected_fish = make_page(ui.root);
    ui.selected_list = lv_list_create(ui.selected_fish);
    lv_obj_set_pos(ui.selected_list, MARGIN, 8);
    lv_obj_set_size(ui.selected_list, APP_SCREEN_W - 2 * MARGIN, 408);
    lv_obj_set_style_bg_color(ui.selected_list, COLOR_LIST, 0);
    lv_obj_set_style_border_width(ui.selected_list, 0, 0);
    ui.selected_hint = make_label(ui.selected_fish, "", &lv_font_montserrat_20, COLOR_DIM);
    lv_obj_set_pos(ui.selected_hint, MARGIN, 450);
    lv_obj_t *confirm = make_button(ui.selected_fish, "Confirm", 200, 58, confirm_fish_clicked);
    lv_obj_set_pos(confirm, 800, 430);
    lv_obj_set_style_bg_color(confirm, lv_color_hex(0x2F6FDE), 0);

    ui.tank_profiles = make_page(ui.root);
    ui.tank_hint = make_label(ui.tank_profiles, "", &lv_font_montserrat_24, COLOR_TEXT);
    lv_obj_set_pos(ui.tank_hint, MARGIN, 8);
    ui.tank_list = lv_list_create(ui.tank_profiles);
    lv_obj_set_pos(ui.tank_list, MARGIN, 52);
    lv_obj_set_size(ui.tank_list, 300, APP_SCREEN_H - HEADER_H - 52 - MARGIN);
    lv_obj_set_style_bg_color(ui.tank_list, COLOR_LIST, 0);
    lv_obj_set_style_border_width(ui.tank_list, 0, 0);
    for (size_t i = 0; i < aquarium_tank_profile_count; i++) {
        lv_obj_t *button = lv_list_add_button(ui.tank_list, NULL, aquarium_tank_profiles[i].name);
        lv_obj_set_height(button, 58);
        lv_obj_set_style_text_color(button, COLOR_TEXT, 0);
        lv_obj_set_style_text_font(button, &lv_font_montserrat_24, 0);
        lv_obj_set_style_border_width(button, 0, 0);
        lv_obj_add_event_cb(button, tank_profile_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
    ui.tank_preview = lv_obj_create(ui.tank_profiles);
    lv_obj_set_pos(ui.tank_preview, 346, 52);
    lv_obj_set_size(ui.tank_preview, 654, 400);
    lv_obj_set_style_border_color(ui.tank_preview, lv_color_hex(0x53697D), 0);
    lv_obj_add_event_cb(ui.tank_preview, draw_tank_preview, LV_EVENT_DRAW_MAIN_END, NULL);
    ui.networks = make_page(ui.root);
    ui.net_status = make_label(ui.networks, "Scanning...", &lv_font_montserrat_24, COLOR_TEXT);
    lv_obj_set_width(ui.net_status, 700);
    lv_obj_set_pos(ui.net_status, MARGIN, 12);
    lv_obj_t *refresh = make_button(ui.networks, "Refresh", 170, 56, open_wifi_clicked);
    lv_obj_set_pos(refresh, APP_SCREEN_W - MARGIN - 170, 4);
    ui.list = lv_list_create(ui.networks);
    lv_obj_set_size(ui.list, APP_SCREEN_W - 2 * MARGIN, APP_SCREEN_H - HEADER_H - 90);
    lv_obj_set_pos(ui.list, MARGIN, 76);
    lv_obj_set_style_bg_color(ui.list, COLOR_LIST, 0);
    lv_obj_set_style_border_width(ui.list, 0, 0);
    lv_obj_set_style_radius(ui.list, 12, 0);

    ui.password = make_page(ui.root);
    ui.ssid_label = make_label(ui.password, "", &lv_font_montserrat_28, COLOR_TEXT);
    lv_obj_set_pos(ui.ssid_label, MARGIN, 0);
    ui.textarea = lv_textarea_create(ui.password);
    lv_textarea_set_one_line(ui.textarea, true);
    lv_textarea_set_password_mode(ui.textarea, true);
    lv_textarea_set_max_length(ui.textarea, PASSWORD_MAX);
    lv_textarea_set_placeholder_text(ui.textarea, "Enter password");
    lv_obj_set_size(ui.textarea, APP_SCREEN_W - 2 * MARGIN, 56);
    lv_obj_set_pos(ui.textarea, MARGIN, 40);
    lv_obj_set_style_text_font(ui.textarea, &lv_font_montserrat_24, 0);
    ui.hint = make_label(ui.password, "", &lv_font_montserrat_20, COLOR_DIM);
    lv_obj_set_pos(ui.hint, MARGIN, 104);
    ui.keyboard = lv_keyboard_create(ui.password);
    lv_keyboard_set_textarea(ui.keyboard, ui.textarea);
    lv_obj_set_size(ui.keyboard, APP_SCREEN_W, 300);
    lv_obj_align(ui.keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(ui.keyboard, password_ready, LV_EVENT_READY, NULL);

    ui.brightness = make_page(ui.root);
    ui.bright_value = make_label(ui.brightness, "", &lv_font_montserrat_32, COLOR_TEXT);
    lv_obj_align(ui.bright_value, LV_ALIGN_TOP_MID, 0, 40);
    ui.slider = lv_slider_create(ui.brightness);
    lv_slider_set_range(ui.slider, 5, 100);
    lv_obj_set_size(ui.slider, 700, 28);
    lv_obj_align(ui.slider, LV_ALIGN_TOP_MID, 0, 150);
    lv_obj_add_event_cb(ui.slider, slider_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(ui.slider, slider_released, LV_EVENT_RELEASED, NULL);
    ui.bright_hint = make_label(ui.brightness, "", &lv_font_montserrat_20, COLOR_DIM);
    lv_obj_align(ui.bright_hint, LV_ALIGN_TOP_MID, 0, 195);

    lv_obj_t *dim_label = make_label(ui.brightness, "Night auto-dim (22:00-07:00, max 10%)",
                                     &lv_font_montserrat_24, COLOR_TEXT);
    lv_obj_set_pos(dim_label, MARGIN + 40, 262);
    ui.dim_switch = lv_switch_create(ui.brightness);
    lv_obj_set_pos(ui.dim_switch, APP_SCREEN_W - MARGIN - 40 - 80, 252);
    lv_obj_add_event_cb(ui.dim_switch, dim_toggled, LV_EVENT_VALUE_CHANGED, NULL);

    ui.clock = make_page(ui.root);
    static const char *const face_names[CLOCK_FACE_COUNT] = {"Flip", "Digital", "Classic", "Diver"};
    for (int i = 0; i < CLOCK_FACE_COUNT; ++i) {
        ui.face_buttons[i] = make_button(ui.clock, face_names[i], 480, 68, NULL);
        lv_obj_add_event_cb(ui.face_buttons[i], face_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_set_pos(ui.face_buttons[i], MARGIN, 12 + i * 80);
    }
    lv_obj_t *clock_app = make_button(ui.clock, "Open clock", 250, 58, select_application_clicked);
    lv_obj_align(clock_app, LV_ALIGN_BOTTOM_RIGHT, -MARGIN, -MARGIN);

    ui.zones = make_page(ui.root);
    ui.zone_list = lv_list_create(ui.zones);
    lv_obj_set_size(ui.zone_list, APP_SCREEN_W - 2 * MARGIN, APP_SCREEN_H - HEADER_H - 20);
    lv_obj_set_pos(ui.zone_list, MARGIN, 0);
    lv_obj_set_style_bg_color(ui.zone_list, COLOR_LIST, 0);
    lv_obj_set_style_border_width(ui.zone_list, 0, 0);
    lv_obj_set_style_radius(ui.zone_list, 12, 0);
    for (int i = 0; i < CLOCK_PREFS_ZONE_COUNT; ++i) {
        lv_obj_t *button = lv_list_add_button(ui.zone_list, NULL, clock_prefs_zones[i].name);
        lv_obj_set_style_text_color(button, COLOR_TEXT, 0);
        lv_obj_set_style_text_font(button, &lv_font_montserrat_24, 0);
        lv_obj_set_style_border_width(button, 0, 0);
        lv_obj_add_event_cb(button, zone_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }

    lv_timer_create(poll_network, POLL_MS, NULL);
    show_page(PAGE_HOME);
}

void settings_ui_open(void)
{
    if (ui.page != PAGE_HOME) return;
    ui.return_to_aquarium = aquarium_is_visible();
    if (ui.return_to_aquarium) aquarium_show(false);
    show_page(PAGE_SETTINGS);
}

bool settings_ui_is_open(void)
{
    return ui.page != PAGE_HOME;
}
