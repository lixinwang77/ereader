idf_component_register(SRCS "ui.c"
                       INCLUDE_DIRS "include"
                       EMBED_FILES "assets/lockscreen_dbg.bin"
                       REQUIRES gfx font input storage transfer esp_timer heap esp_app_format)
