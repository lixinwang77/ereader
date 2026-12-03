idf_component_register(
    SRCS "storage.c"
    INCLUDE_DIRS "include"
    EMBED_FILES "demo.ebk"
    REQUIRES
        fatfs
        sdmmc
        joltwallet__littlefs
        nvs_flash
)
