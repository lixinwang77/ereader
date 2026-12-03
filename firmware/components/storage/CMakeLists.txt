idf_component_register(
    SRCS "storage.c"
    INCLUDE_DIRS "include"
    REQUIRES
        fatfs
        sdmmc
        joltwallet__littlefs
        nvs_flash
)
