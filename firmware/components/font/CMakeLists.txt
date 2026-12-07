idf_component_register(SRCS "font.c" "font_data.c"
                       INCLUDE_DIRS "include"
                       REQUIRES gfx
                       PRIV_REQUIRES heap esp_timer log)
