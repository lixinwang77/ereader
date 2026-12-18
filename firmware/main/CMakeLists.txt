idf_component_register(
    SRCS "main.c" "panel_status.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_uart esp_driver_usb_serial_jtag gfx epd_driver transfer nvs_flash storage input ui power esp_timer esp_system
)
