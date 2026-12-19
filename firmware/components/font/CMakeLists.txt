idf_component_register(SRCS "font.c" "font_data.c"
                       INCLUDE_DIRS "include"
                       REQUIRES gfx
                       PRIV_REQUIRES heap esp_timer log)
# Glyph drawing runs for every character of every page; -O2 instead of -Og.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
