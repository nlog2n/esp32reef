idf_component_register(
    SRCS
        "main.c"
        "aquarium/aquarium.c"
        "capture/screen_capture.c"
        "clock/clock_prefs.c"
        "clock/clock_views.c"
        "clock/flip_face.c"
        "net/wifi_profiles.c"
        "net/wifi_service.c"
        "settings/brightness.c"
        "settings/settings_ui.c"
    INCLUDE_DIRS "capture" "aquarium" "clock" "net" "settings"
    PRIV_REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_timer esp_lcd esp_driver_jpeg esp_driver_usb_serial_jtag)

idf_build_get_property(aquarium_python PYTHON)
set(aquarium_generator "${CMAKE_CURRENT_SOURCE_DIR}/aquarium/generate_config.py")
set(aquarium_fish_json "${CMAKE_CURRENT_SOURCE_DIR}/../config/fish_catalog.json")
set(aquarium_roster_json "${CMAKE_CURRENT_SOURCE_DIR}/../config/fish_roster.json")
set(aquarium_shapes_json "${CMAKE_CURRENT_SOURCE_DIR}/../config/fish_shapes.json")
set(aquarium_tank_json "${CMAKE_CURRENT_SOURCE_DIR}/../config/tank_profiles.json")
set(aquarium_data "${CMAKE_CURRENT_BINARY_DIR}/aquarium_data.c")
add_custom_command(
    OUTPUT "${aquarium_data}"
    COMMAND "${aquarium_python}" "${aquarium_generator}"
            "${aquarium_fish_json}" "${aquarium_roster_json}" "${aquarium_shapes_json}" "${aquarium_tank_json}" "${aquarium_data}"
    DEPENDS "${aquarium_generator}" "${aquarium_fish_json}" "${aquarium_roster_json}" "${aquarium_shapes_json}" "${aquarium_tank_json}"
    VERBATIM)
target_sources(${COMPONENT_LIB} PRIVATE "${aquarium_data}")
