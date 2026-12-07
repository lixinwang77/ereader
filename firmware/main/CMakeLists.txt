idf_component_register(
    SRCS "main.c" "panel_status.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_uart gfx epd_driver transfer nvs_flash storage input ui power esp_timer
)
