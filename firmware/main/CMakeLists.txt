idf_component_register(
    SRCS "main.c" "panel_status.c"
    INCLUDE_DIRS "."
    REQUIRES epd_driver transfer nvs_flash storage input ui power esp_timer
)
