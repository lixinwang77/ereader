idf_component_register(
    SRCS "storage.c" "sd_hotplug.c" "font_file.c"
    INCLUDE_DIRS "include"
    REQUIRES
        fatfs
        sdmmc
        joltwallet__littlefs
        nvs_flash
        esp_driver_gpio
        esp_timer
)
