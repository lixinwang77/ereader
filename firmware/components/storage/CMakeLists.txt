idf_component_register(
    SRCS "storage.c" "sd_hotplug.c"
    INCLUDE_DIRS "include"
    EMBED_FILES "demo.ebk"
    REQUIRES
        fatfs
        sdmmc
        joltwallet__littlefs
        nvs_flash
        esp_driver_gpio
        esp_timer
)
